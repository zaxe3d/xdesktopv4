#include "WebSocket.hpp"
#include <boost/signals2.hpp>
#include <boost/asio/post.hpp>
#include <boost/log/trivial.hpp>

namespace Slic3r {
Websocket::Websocket(string host, int port, net::io_context& ioc) :
    m_resolver(net::make_strand(ioc)),
    m_ws(net::make_strand(ioc)),
    m_host(host),
    m_port(port),
    m_executor(ioc.get_executor()) { }

void Websocket::run()
{
    // Starts the asynchronous connect chain: resolve -> connect -> handshake -> read loop.
    // Every step is time limited, so an unreachable printer fails within seconds instead of
    // blocking the thread for the OS connect timeout. Failures end in onErrorSignal once.
    try {
        m_resolver.async_resolve(m_host, std::to_string(m_port),
                                 beast::bind_front_handler(&Websocket::onResolve, shared_from_this()));
    } catch (...) {
        fail("Unknown websocket error.");
    }
}

void Websocket::fail(const string& message)
{
    if (m_failed) return; // report the end of the connection only once.
    m_failed = true;
    m_connected = false;
    onErrorSignal(message);
}

void Websocket::onResolve(beast::error_code ec, tcp::resolver::results_type results)
{
    if (m_closing) return fail("Connection closed.");
    if (ec) return fail(ec.message());
    try {
        // Connect timeout; the websocket stream handles its own timeouts after this step.
        beast::get_lowest_layer(m_ws).expires_after(std::chrono::seconds(CONNECT_TIMEOUT_SECONDS));
        beast::get_lowest_layer(m_ws).async_connect(results, beast::bind_front_handler(&Websocket::onConnect, shared_from_this()));
    } catch (...) {
        fail("Unknown websocket error.");
    }
}

void Websocket::onConnect(beast::error_code ec, tcp::resolver::results_type::endpoint_type)
{
    if (m_closing) return fail("Connection closed.");
    if (ec) return fail(ec.message());
    try {
        beast::get_lowest_layer(m_ws).expires_never();
        // Handshake timeout; no idle timeout until the session is up.
        m_ws.set_option(websocket::stream_base::timeout{
            std::chrono::seconds(CONNECT_TIMEOUT_SECONDS), // handshake timeout
            websocket::stream_base::none(),                // idle timeout
            false                                          // internal ping
        });
        // Same decorator as before (applies to responses, so the request headers are unchanged).
        m_ws.set_option(websocket::stream_base::decorator([](websocket::response_type& req)
                    { req.set(http::field::user_agent,
                            string(BOOST_BEAST_VERSION_STRING) +
                            " websocket-xdesktop"); }));
        m_ws.async_handshake(m_host, "/", beast::bind_front_handler(&Websocket::onHandshake, shared_from_this()));
    } catch (...) {
        fail("Unknown websocket error.");
    }
}

void Websocket::onHandshake(beast::error_code ec)
{
    if (m_closing) return fail("Connection closed.");
    if (ec) return fail(ec.message());
    try {
        m_connected = true;
        onConnectSignal(); // signal connected.

        // set timeouts
        m_ws.set_option(stream_base::timeout{
            std::chrono::seconds(30), // handshake timeout
            std::chrono::seconds(30), // idle timeout
            true // internal ping
        });

        // start reading...
        m_ws.async_read(m_buffer, beast::bind_front_handler(&Websocket::onRead, shared_from_this()));
    } catch (...) {
        fail("Unknown websocket error.");
    }
}

void Websocket::onRead(beast::error_code ec, size_t bytesTransferred)
{
    try {
        // A graceful close ends the session like an error does, so the machine gets removed.
        if (ec == websocket::error::closed) return fail("Connection closed by the printer.");
        if (ec) fail(ec.message());
        else {
            auto message = beast::buffers_to_string(m_buffer.data());
            m_buffer.consume(bytesTransferred); // remove the data that was read.
            //BOOST_LOG_TRIVIAL(debug) << "Websocket - onMachineMessage: " << message;
            onReadSignal(message);
            m_ws.async_read(m_buffer, beast::bind_front_handler(&Websocket::onRead, shared_from_this()));
        }
    } catch(beast::error_code e) {
        fail(e.message());
    } catch (...) {
        fail("Unknown websocket error.");
    }
}

void Websocket::send(string message)
{
    // May be called from the GUI thread: the stream is only used on the io thread, so hand the
    // message over. The io_context must still exist; NetworkMachine guarantees that by calling
    // this only under its m_ws mutex while it holds the websocket.
    net::post(m_executor, [self = shared_from_this(), message = std::move(message)]() mutable {
        self->queueWrite(std::move(message));
    });
}

void Websocket::close()
{
    // Same threading rules as send().
    net::post(m_executor, [self = shared_from_this()]() { self->doClose(); });
}

void Websocket::queueWrite(string message)
{
    if (m_closing || !m_connected) {
        BOOST_LOG_TRIVIAL(warning) << "Websocket - not connected, message dropped.";
        return;
    }
    m_writeQueue.push_back(std::move(message));
    if (m_writeQueue.size() == 1) // otherwise a write is in progress and will continue with the queue.
        doWrite();
}

void Websocket::doWrite()
{
    m_ws.async_write(net::buffer(m_writeQueue.front()), beast::bind_front_handler(&Websocket::onWrite, shared_from_this()));
}

void Websocket::onWrite(beast::error_code ec, size_t)
{
    if (ec) {
        m_writeQueue.clear();
        return fail(ec.message());
    }
    m_writeQueue.pop_front();
    if (!m_writeQueue.empty() && !m_closing)
        doWrite();
}

void Websocket::doClose()
{
    if (m_closing) return;
    m_closing = true;
    m_connected = false;
    // Abort whatever is pending (resolve, connect, handshake, read, write). The handlers then
    // complete with an error and the io_context runs out of work, so the thread ends.
    m_resolver.cancel();
    beast::get_lowest_layer(m_ws).close();
}

Websocket::~Websocket()
{
}
} // namespace Slic3r
