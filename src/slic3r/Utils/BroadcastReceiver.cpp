#include "BroadcastReceiver.hpp"

#include <boost/format.hpp>

namespace Slic3r {
wxDEFINE_EVENT(EVT_BROADCAST_RECEIVED, wxCommandEvent);

BroadcastReceiver::BroadcastReceiver() {
    wxSocketBase::Initialize();

    Connect(UDP_SOCKET, wxEVT_SOCKET, wxSocketEventHandler(BroadcastReceiver::onBroadcastReceivedEvent));

    createSocket();
}

BroadcastReceiver::~BroadcastReceiver()
{
    destroySocket();
}

bool BroadcastReceiver::restart()
{
    BOOST_LOG_TRIVIAL(info) << "BroadcastReceiver - Restarting.";
    return createSocket();
}

bool BroadcastReceiver::createSocket()
{
    destroySocket();

    m_localAddress.AnyAddress(); // bind to any address (0.0.0.0)
    m_localAddress.Service(BROADCAST_PORT);

    // NOWAIT: never block the GUI thread in RecvFrom.
    m_socket = new wxDatagramSocket(m_localAddress, wxSOCKET_REUSEADDR | wxSOCKET_NOWAIT);
    if (!m_socket->IsOk()) {
        BOOST_LOG_TRIVIAL(warning) << "BroadcastReceiver: Cannot bind to broadcast socket.";
        destroySocket(); // isOk() is false now; NetworkMachineManager retries via restart().
        return false;
    }

    m_socket->SetEventHandler(*this, UDP_SOCKET);
    m_socket->SetNotify(wxSOCKET_INPUT_FLAG | wxSOCKET_LOST_FLAG);
    m_socket->Notify(true);

    BOOST_LOG_TRIVIAL(info) << boost::format("BroadcastReceiver - Started listenning on port [%1%].") % BROADCAST_PORT;
    return true;
}

void BroadcastReceiver::destroySocket()
{
    if (!m_socket)
        return;
    m_socket->Notify(false);
    // Destroy() closes the socket now and deletes the object when idle, so no socket event
    // can reach a deleted socket.
    m_socket->Destroy();
    m_socket = nullptr;
}

void BroadcastReceiver::onBroadcastReceivedEvent(wxSocketEvent& event)
{
    // Ignore events of a socket that has been replaced in the meantime.
    if (!m_socket || event.GetSocket() != m_socket)
        return;

    switch(event.GetSocketEvent()) {
        case wxSOCKET_INPUT: {
            wxString s;
            try {
                wxIPV4address addr;
                addr.Service(BROADCAST_PORT);
                char buf[BUFFER_SIZE];
                m_socket->Notify(false);
                size_t n = m_socket->RecvFrom(addr, buf, sizeof(buf)).LastCount();
                if (n)
                    s = wxString::FromUTF8(buf, n);
                else
                    BOOST_LOG_TRIVIAL(warning) << "BroadcastReceiver - Failed to receive data.";
            } catch(exception const& e) {
                BOOST_LOG_TRIVIAL(info) << boost::format("BroadcastReceiver - onBroadcastReceivedEvent: Exception occured: [%1%].") % e.what();
            }
            // Always turn notifications back on, otherwise the receiver stays deaf for the rest of the session.
            if (m_socket)
                m_socket->Notify(true);

            if (!s.empty()) {
                //BOOST_LOG_TRIVIAL(debug) << boost::format("BroadcastReceiver - Received: %1%.") % s;
                wxCommandEvent evt(EVT_BROADCAST_RECEIVED);
                evt.SetEventObject(this);
                evt.SetString(s);
                wxPostEvent(this, evt);
            }
            break;
        }
        case wxSOCKET_LOST:
            BOOST_LOG_TRIVIAL(warning) << "BroadcastReceiver - Socket lost, re-binding.";
            restart();
            break;
        default:
            BOOST_LOG_TRIVIAL(warning) << "BroadcastReceiver - onBroadcastReceivedEvent: Unexpected event!.";
    }
}
} // namespace Slic3r
