#ifndef slic3r_WebSocket_hpp_
#define slic3r_WebSocket_hpp_

#include <boost/signals2.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>
#include <boost/chrono.hpp>
#include <boost/thread/thread.hpp>

#include <deque>
#include <memory>
#include <string>

namespace beast = boost::beast;         // from <boost/beast.hpp>
namespace http = beast::http;           // from <boost/beast/http.hpp>
namespace websocket = beast::websocket; // from <boost/beast/websocket.hpp>
namespace net = boost::asio;            // from <boost/asio.hpp>
namespace sig = boost::signals2;

using tcp = boost::asio::ip::tcp;       // from <boost/asio/ip/tcp.hpp>
using namespace std;
using namespace beast::websocket;

namespace Slic3r {
class Websocket : public enable_shared_from_this<Websocket>
{
public:
    Websocket(string host, int port, net::io_context& ioc);
    ~Websocket();

    void run(); // starts the asynchronous connect; then run the io_context in this thread.

    void send(string message); // queues a message; thread safe, dropped if not connected.
    void close(); // closes the connection on the io thread; thread safe.

    // signals
    typedef sig::signal<void ()> ConnectEvent;
    typedef sig::signal<void (string message)> ReadEvent;
    typedef sig::signal<void (string message)> ErrorEvent;

    typedef ReadEvent::slot_type ReadEventHandler;
    typedef ConnectEvent::slot_type ConnectEventHandler;
    typedef ErrorEvent::slot_type ErrorEventHandler;

    sig::connection addReadEventHandler(ReadEventHandler handler) { return onReadSignal.connect(handler); }
    sig::connection addConnectEventHandler(ConnectEventHandler handler) { return onConnectSignal.connect(handler); }
    sig::connection addErrorEventHandler(ErrorEventHandler handler) { return onErrorSignal.connect(handler); }

    ReadEvent onReadSignal;
    ConnectEvent onConnectSignal;
    ErrorEvent onErrorSignal;
private:
    static constexpr int CONNECT_TIMEOUT_SECONDS = 5; // connect and handshake time limit.

    void onResolve(beast::error_code ec, tcp::resolver::results_type results);
    void onConnect(beast::error_code ec, tcp::resolver::results_type::endpoint_type endpoint);
    void onHandshake(beast::error_code ec);
    void onRead(beast::error_code ec, size_t bytesTransferred);
    void fail(const string& message); // emits onErrorSignal at most once.
    void queueWrite(string message);
    void doWrite();
    void onWrite(beast::error_code ec, size_t bytesTransferred);
    void doClose();

    websocket::stream<beast::tcp_stream> m_ws; // socket.
    beast::flat_buffer m_buffer; // buffer.
    tcp::resolver m_resolver;

    string m_host;
    int m_port;
    net::io_context::executor_type m_executor; // the io thread; used to hand over send()/close().

    // Only touched on the io thread.
    bool m_failed{false};
    bool m_connected{false};
    bool m_closing{false};
    std::deque<string> m_writeQueue; // one async_write at a time.
};
} // namespace Slic3r
#endif // slic3r_WebSocket_hpp_
