#ifndef slic3r_BroadcastReceiver_hpp_
#define slic3r_BroadcastReceiver_hpp_

#include <boost/log/trivial.hpp>

#include <wx/app.h>
#include <wx/sckaddr.h>
#include <wx/socket.h>
#include <wx/event.h>

#define BROADCAST_PORT 9295
#define BUFFER_SIZE 1024

using namespace std;

namespace Slic3r {
enum
{
    UDP_SOCKET = 200
};

wxDECLARE_EVENT(EVT_BROADCAST_RECEIVED, wxCommandEvent);

class BroadcastReceiver : public wxEvtHandler
{
public:
    BroadcastReceiver();
    ~BroadcastReceiver();

    void onBroadcastReceivedEvent(wxSocketEvent& event);

    // Closes and re-binds the UDP socket (e.g. after a bind failure, sleep/wake or a network change).
    bool restart();
    bool isOk() const { return m_socket && m_socket->IsOk(); }
private:
    bool createSocket();
    void destroySocket();

    wxIPV4address m_localAddress;
    wxDatagramSocket* m_socket{nullptr};
};
} // namespace Slic3r
#endif // slic3r_BroadcastReceiver_hpp
