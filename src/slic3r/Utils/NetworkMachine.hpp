#ifndef slic3r_NetworkMachine_hpp_
#define slic3r_NetworkMachine_hpp_

#include "WebSocket.hpp"

#include <algorithm> // std::min
#include <atomic>
#include <ctime>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>

#include <boost/unordered_map.hpp>
#include <boost/thread.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/algorithm/string.hpp>
#include <boost/bind.hpp>
#include <curl/curl.h>

#include <wx/bitmap.h>
#include <wx/event.h>
#include <wx/versioninfo.h>

using namespace std;
using namespace boost::algorithm;
using namespace boost::property_tree;
using boost::mutex;
using boost::lock_guard;
using boost::unordered_map;

namespace Slic3r {
class NetworkMachine; // forward declaration.

// custome connection established message.
struct MachineEvent : public wxEvent
{
    NetworkMachine* nm;
    MachineEvent(wxEventType eventType, NetworkMachine* nm, int winid) :
        wxEvent(winid, eventType),
        nm(nm)
        {}
    virtual wxEvent *Clone() const { return new MachineEvent(*this); }
};

// custome new mesage event.
struct MachineNewMessageEvent : public wxEvent
{
    ptree pt;
    NetworkMachine* nm;
    string event;
    MachineNewMessageEvent(wxEventType eventType, string event, boost::property_tree::ptree pt, NetworkMachine* nm, int winid) :
        wxEvent(winid, eventType),
        event(event),
        pt(pt),
        nm(nm)
        {}
    virtual wxEvent *Clone() const { return new MachineNewMessageEvent(*this); }
};

// Machine events. Open, close and new message for the NetworkMachineContainer
wxDECLARE_EVENT(EVT_MACHINE_OPEN, MachineEvent);
wxDECLARE_EVENT(EVT_MACHINE_CLOSE, MachineEvent);
wxDECLARE_EVENT(EVT_MACHINE_NEW_MESSAGE, MachineNewMessageEvent);
wxDECLARE_EVENT(EVT_MACHINE_AVATAR_READY, wxCommandEvent);

struct MachineStates { // states.
    bool uploading_zaxe_file;
    bool calibrating;
    bool bedOccupied;
    bool bedDirty;
    bool usbPresent;
    bool preheat;
    bool printing;
    bool heating;
    bool paused;
    bool hasError;
    bool filamentPresent;
    bool ledsSwitchedOn;
    bool updatingFw;
    bool has_update;
    bool machine_start_gcode_active;

    inline bool ptreeStringtoBool(ptree pt, string prop) {
        return pt.get<string>(prop, "False") == "True";
    }

    bool is_calibrating() { return calibrating || (machine_start_gcode_active && printing && !heating); }
};

struct MachineAttributes // attributes.
{
    string file_name;
    string nozzle;
    string filament_color;
    string printing_file;
    string material;
    string material_label;
    string device_model;
    bool has_pin;
    bool has_nfc_spool;
    int remaining_filament;
    bool is_lite;
    bool is_http;
    bool is_none_TLS;
    bool snapshot_URL;
    float elapsed_time;
    string estimated_time;
    time_t start_time;
    float nozzle_temp;
    float target_nozzle_temp;
    float bed_temp;
    float target_bed_temp;
    wxVersionInfo firmware_version;
    int current_layer;
    int total_layers;

    inline std::string toString()
    {
        std::stringstream ss;
        ss << "file_name: " << file_name << std::endl;
        ss << "nozzle: " << nozzle << std::endl;
        ss << "filament_color: " << filament_color << std::endl;
        ss << "printing_file: " << printing_file << std::endl;
        ss << "material: " << material << std::endl;
        ss << "material_label: " << material_label << std::endl;
        ss << "device_model: " << device_model << std::endl;
        ss << "has_pin: " << has_pin << std::endl;
        ss << "has_nfc_spool: " << has_nfc_spool << std::endl;
        ss << "remaining_filament: " << remaining_filament << std::endl;
        ss << "is_lite: " << is_lite << std::endl;
        ss << "is_http: " << is_http << std::endl;
        ss << "is_none_TLS: " << is_none_TLS << std::endl;
        ss << "snapshot_URL: " << snapshot_URL << std::endl;
        ss << "elapsed_time: " << elapsed_time << std::endl;
        ss << "estimated_time: " << estimated_time << std::endl;
        ss << "start_time: " << start_time << std::endl;
        ss << "nozzle_temp: " << nozzle_temp << std::endl;
        ss << "target_nozzle_temp: " << target_nozzle_temp << std::endl;
        ss << "bed_temp: " << bed_temp << std::endl;
        ss << "target_bed_temp: " << target_bed_temp << std::endl;
        ss << "firmware_version: " << firmware_version.ToString() << std::endl;
        ss << "current_layer: " << current_layer << std::endl;
        ss << "total_layers: " << total_layers << std::endl;
        return ss.str();
    }
};

struct UploadProgressInfo
{
    std::string transferred_size;
    std::string total_size;
    std::string transfer_speed;
    int         progress{0};
    inline std::string to_string()
    {
        std::stringstream ss;
        ss << "progress: " << progress << std::endl;
        ss << "transferred_size: " << transferred_size << std::endl;
        ss << "total_size: " << total_size << std::endl;
        ss << "transfer_speed: " << transfer_speed << std::endl;
        return ss.str();
    }
};

class NetworkMachine : public std::enable_shared_from_this<NetworkMachine> // always owned by a shared_ptr (NetworkMachineContainer::addMachine)
{
public:
    NetworkMachine(string ip, int port, string name, wxEvtHandler* hndlr); // construct network machine.
    ~NetworkMachine();

    void run(); // start network machine by connecting to ws.
    void ftpRun(); // start downloading avatar in another thread.
    void snapshotDownload();

    // Actions
    void unloadFilament(const std::string& pin);
    void sayHi();
    void togglePreheat(const std::string& pin);
    void toggleLeds();
    void cancel(const std::string& pin);
    void pause(const std::string& pin);
    void resume(const std::string& pin);
    void uploadHTTP(const char *filename, const char *uploadAs = "");
    void uploadFTP(const char *filename, const std::string& pin, const char *uploadAs = "");
    void uploadHTTPS(const char *filename, const std::string& pin, const char *uploadAs = "");
    void upload(const char *filename, const std::string& pin, const char *uploadAs = "");
    // Asks the running upload to stop; its transfer progress callback aborts the transfer.
    // Called on the GUI thread, read on the upload thread.
    void cancelUpload();
    bool isUploadCancelRequested() const { return m_cancel_upload.load(); }
    void downloadAvatar();
    void changeName(const char *new_name);
    void fw_update();
    void set_bed_ready();

    // Stops reporting events and closes the websocket on its io thread, so run() returns.
    void shutdown();
    // True once run() has returned: the connection attempt or session is over and its close
    // event (if any) has already been posted.
    bool isFinished() const { return m_finished.load(); }

    string id; // unique id of the machine.
    string name; // name of the machine.
    string ip; // ip of the machine.
    int port; // port number of the web socket server on machine.

    int progress = 0;
    std::shared_ptr<UploadProgressInfo> upload_progress_info;
    CURL *curl_handle = nullptr;

    wxEvtHandler* m_evtHandler; // parent event handler.

    MachineAttributes* attr; // attributes,
    MachineStates* states; // states,
    boost::thread runnerThread;
    boost::thread ftpThread;

    wxBitmap& getAvatar() {
        boost::lock_guard<boost::mutex> avatarlock(m_avatarMtx);
        return m_avatar;
    }
    bool isBusy() {
        return states->printing || states->heating || states->calibrating || states->paused || states->uploading_zaxe_file || states->updatingFw;
    }
private:
#ifdef _WIN32
    USHORT m_httpPort = 80;
    USHORT m_ftpPort = 9494;
    USHORT m_httpsPort = 9999;
    USHORT m_snapshotPort = 9998;
#else
    ushort m_httpPort = 80;
    ushort m_ftpPort = 9494;
    ushort m_httpsPort = 9999;
    ushort m_snapshotPort = 9998;
#endif

    // Websocket callbacks.
    void onWSConnect(); // Websocket connect callback.
    void onWSRead(string message); // Websocket read message callback.
    void onWSError(string message); // Websocket error callback.

    void request(const std::string& command, const std::string& pin = ""); // does a request with intended command on device.
    void send(ptree pt); // sends ptree as json string to websocket (m_ws).
    void onUploadCancelled(); // upload thread: resets the uploading state after a cancelled transfer.

    // Websocket of the running session; set and reset by run() on the io thread, used by send()
    // and shutdown() on the GUI thread. Only accessed under m_ws_mtx, and only while it is set
    // does its io_context exist.
    std::shared_ptr<Websocket> m_ws;
    std::mutex m_ws_mtx;
    wxBitmap m_avatar; // avatar image via FTP.
    boost::mutex m_avatarMtx; // allows read operations on m_avatar without locking.
    std::atomic<bool> m_running{true}; // cleared by shutdown(); not set in run() so a shutdown before the thread starts is kept.
    std::atomic<bool> m_finished{false}; // set at the end of run().
    std::atomic<bool> m_close_posted{false}; // only one EVT_MACHINE_CLOSE per machine.
    std::atomic<bool> m_cancel_upload{false}; // set by cancelUpload(), cleared when an upload starts.

    std::mutex m_ftp_mtx;
};

class NetworkMachineContainer : public std::enable_shared_from_this<NetworkMachineContainer>, public wxEvtHandler
{
public:
    NetworkMachineContainer();
    ~NetworkMachineContainer();
    shared_ptr<NetworkMachine> addMachine(string ip, int port, string name);
    // Removes the entry for ip. When expected is given, the entry is only removed if it still
    // belongs to that machine (a newer connection to the same ip is left alone).
    void removeMachine(string ip, const NetworkMachine* expected = nullptr);
    // Removes only entries whose runner thread has returned (isFinished()); entries whose
    // connection attempt may still be running are kept. Returns the number removed.
    size_t removeFinishedMachines();
    // Returns the entry that is exactly this machine, or nullptr. Compares pointers only, so a
    // stale pointer is never dereferenced.
    shared_ptr<NetworkMachine> findMachine(const NetworkMachine* nm);
private:
    // Keeps a removed machine alive until events it already posted to this handler are processed.
    void retire(shared_ptr<NetworkMachine> nm);

    boost::mutex m_mtx; // allows read operations on m_machineMap without locking.
    boost::unordered_map<std::string, shared_ptr<NetworkMachine>> m_machineMap;
};

} // namespace Slic3r
#endif // slic3r_NetworkMachine_hpp_
