#include "NetworkMachine.hpp"
#include <libslic3r/Utils.hpp>
#include <libslic3r/format.hpp>
#include "Http.hpp"
#include "../GUI/GUI_App.hpp"
#include "../GUI/NotificationManager.hpp"
#include "ZaxeDeviceCapabilities.hpp"

#include <wx/mstream.h>

namespace fs = boost::filesystem;

namespace {
void _push_notification(const wxString& text)
{
    Slic3r::GUI::wxGetApp()
        .plater()
        ->get_notification_manager()
        ->push_notification(Slic3r::GUI::NotificationType::CustomNotification,
                            Slic3r::GUI::NotificationManager::NotificationLevel::PrintInfoShortNotificationLevel,
                            Slic3r::format(_u8L("%s command has been sent to printer!"), text));
}
} // namespace

namespace Slic3r {
wxDEFINE_EVENT(EVT_MACHINE_OPEN, MachineEvent);
wxDEFINE_EVENT(EVT_MACHINE_CLOSE, MachineEvent);
wxDEFINE_EVENT(EVT_MACHINE_NEW_MESSAGE, MachineNewMessageEvent);
wxDEFINE_EVENT(EVT_MACHINE_AVATAR_READY, wxCommandEvent);

NetworkMachine::NetworkMachine(string ip, int port, string name, wxEvtHandler* hndlr)
    : ip(ip)
    , port(port)
    , name(name)
    , m_evtHandler(hndlr)
    , attr(new MachineAttributes())
    , states(new MachineStates())
    , upload_progress_info{std::make_shared<UploadProgressInfo>()}
{}

void NetworkMachine::run()
{
    // This runs on the detached runnerThread, which holds its own shared_ptr to this machine
    // (see NetworkMachineContainer::addMachine), so removing the container entry cannot free it here.
    {
        net::io_context ioc; // The io_context is required for websocket I/O
        try {
            auto ws = make_shared<Websocket>(ip, port, ioc); // Run the websocket for this machine.
            ws->addReadEventHandler(boost::bind(&NetworkMachine::onWSRead, this, _1));
            ws->addConnectEventHandler(boost::bind(&NetworkMachine::onWSConnect, this));
            ws->addErrorEventHandler(boost::bind(&NetworkMachine::onWSError, this, _1));
            {
                std::lock_guard<std::mutex> lock(m_ws_mtx);
                m_ws = ws;
            }
            // shutdown() before this point found no websocket to close; honour it here.
            if (m_running) {
                ws->run(); // starts the asynchronous connect.
                ioc.run(); // Run the I/O service.
            }
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine - run: exception [%1%] on machine [%2% - %3%].") % e.what() % name % ip;
        } catch (...) {
            BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine - run: unknown exception on machine [%1% - %2%].") % name % ip;
        }
        // Drop the websocket before its io_context goes away. From now on send() and shutdown()
        // are no-ops; handlers still queued in ioc are destroyed with it.
        std::lock_guard<std::mutex> lock(m_ws_mtx);
        m_ws.reset();
    }
    // The session is over. Make sure the GUI is told once, so the container entry is removed
    // and this ip can be connected again later.
    if (!m_close_posted)
        onWSError("Connection finished.");
    m_finished = true;
}

void NetworkMachine::shutdown()
{
    m_running = false;
    std::lock_guard<std::mutex> lock(m_ws_mtx);
    if (m_ws)
        m_ws->close(); // only posts to the io thread, never blocks the caller.
}

void NetworkMachine::onWSConnect()
{
}

void NetworkMachine::onWSError(string message)
{
    if (m_running) {
        BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine - WS error: %1% on machine [%2% - %3%].") % message % name % ip;
    } else {
        // shutdown() closed the connection on purpose (app exit, machine removed): not an error.
        BOOST_LOG_TRIVIAL(info) << boost::format("Networkmachine - closed by shutdown: %1% on machine [%2% - %3%].") % message % name % ip;
    }
    if (m_close_posted.exchange(true)) return; // already reported.
    if (!m_running) return;
    MachineEvent evt(EVT_MACHINE_CLOSE, this, wxID_ANY);
    evt.SetEventObject(this->m_evtHandler);
    wxPostEvent(this->m_evtHandler, evt);
}

void NetworkMachine::onWSRead(string message)
{
    //BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine onReadWS: %1%") % message;
    if (!m_running) return;

    stringstream jsonStream;
    jsonStream.str(message);
    ptree pt; // construct root obj.
    read_json(jsonStream, pt);

    auto get_material_label = [&]() {
        if (pt.get_optional<std::string>("material_label").is_initialized()) {
            return pt.get<string>("material_label", "zaxe_abs");
        }

        std::map<std::string, std::string> materialMap =
            {{"zaxe_abs", "Zaxe ABS"},
             {"zaxe_pla", "Zaxe PLA"},
             {"zaxe_flex", "Zaxe FLEX"},
             {"zaxe_petg", "Zaxe PETG"},
             {"custom", "Custom"}};

        auto material = to_lower_copy(pt.get<string>("material", "zaxe_abs"));

        if (auto iter = materialMap.find(material); iter != materialMap.end())
            return iter->second;
        return material;
    };

    try {
        auto event = pt.get<string>("event");
        if (event == "ping" || event == "temperature_change") return; // ignore...
        //BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine event. [%1%:%2% - %3%]") % name % ip % event;
        if (event == "hello") {
            //name = pt.get<string>("name", name); // already got this from broadcast receiver. might be good for static ip.
            attr->device_model = to_lower_copy(pt.get<string>("device_model", "x1"));
            attr->material = to_lower_copy(pt.get<string>("material", "zaxe_abs"));
            attr->material_label = get_material_label();
            attr->nozzle = pt.get<string>("nozzle", "0.4");
            attr->is_lite = is_there(attr->device_model, {"lite", "x3"});
            attr->is_http = pt.get<string>("protocol", "") == "http";
            attr->is_none_TLS = is_there(attr->device_model, {"z2", "z3", "z4", "x4", "zmaxduex"}) || attr->is_lite;
            // printing
            attr->printing_file = pt.get<string>("filename", "");
            attr->elapsed_time = pt.get<float>("elapsed_time", 0);
            attr->estimated_time = pt.get<string>("estimated_time", "");
            attr->start_time = wxDateTime::Now().GetTicks() - static_cast<time_t>(attr->elapsed_time);
            if (!attr->is_lite) {
                attr->has_pin = to_lower_copy(pt.get<string>("has_pin", "false")) == "true";
                attr->has_nfc_spool = to_lower_copy(pt.get<string>("has_nfc_spool", "false")) == "true";
                attr->filament_color = to_lower_copy(pt.get<string>("filament_color", "unknown"));
                attr->remaining_filament = pt.get<int>("filament_remaining", 0);
            }
            vector<string> fwV;
            split(fwV, to_lower_copy(pt.get<string>("version", "1.0.0")), is_any_of("."));
            attr->firmware_version = wxVersionInfo("v", stoi(fwV[0]), stoi(fwV[1]), stoi(fwV[2]));

            attr->current_layer = pt.get<int>("current_layer", -1);
            attr->total_layers = pt.get<int>("total_layers", -1);
        }
        if (event == "hello" || event == "states_update") {
            auto _calibrating  = states->ptreeStringtoBool(pt, "is_calibrating");
            auto _bed_occupied = states->ptreeStringtoBool(pt, "is_bed_occupied");
            auto _bed_dirty    = states->ptreeStringtoBool(pt, "is_bed_dirty");
            auto _printing     = states->ptreeStringtoBool(pt, "is_printing");
            auto _heating      = states->ptreeStringtoBool(pt, "is_heating");
            if (_calibrating != states->calibrating || _bed_occupied != states->bedOccupied || _bed_dirty != states->bedDirty ||
                _printing != states->printing || _heating != states->heating) {
                downloadAvatar();
            }

            states->calibrating    = _calibrating;
            states->bedOccupied    = _bed_occupied;
            states->bedDirty       = _bed_dirty;
            states->usbPresent     = states->ptreeStringtoBool(pt, "is_usb_present");
            states->preheat        = states->ptreeStringtoBool(pt, "is_preheat");
            states->printing       = _printing;
            states->heating        = _heating;
            states->paused         = states->ptreeStringtoBool(pt, "is_paused");
            states->hasError       = states->ptreeStringtoBool(pt, "is_error");
            states->ledsSwitchedOn = states->ptreeStringtoBool(pt, "is_leds");
            states->updatingFw     = states->ptreeStringtoBool(pt, "is_downloading");
            states->has_update     = states->ptreeStringtoBool(pt, "has_update");
            states->filamentPresent= attr->firmware_version.GetMinor() >= 3 && attr->firmware_version.GetMinor() >= 5 // Z3 and FW>=3.5
                                         ? states->ptreeStringtoBool(pt, "is_filament_present") : true;
            states->machine_start_gcode_active = states->ptreeStringtoBool(pt, "is_machine_start_gcode_active");
        }

        if (event == "print_progress" || event == "temperature_progress" || event == "calibration_progress") {
            progress                    = static_cast<int>(pt.get<float>("progress", 0.f));
            states->uploading_zaxe_file = false;
        } else if (event == "upload_done") {
            states->uploading_zaxe_file = false;
        }

        if (event == "new_name")
            name = pt.get<string>("name", "Zaxe");
        if (event == "material_change") {
            attr->material = to_lower_copy(pt.get<string>("material", "zaxe_abs"));
            attr->material_label = get_material_label();
        }
        if (event == "nozzle_change")
            attr->nozzle = pt.get<string>("nozzle", "0.4");
        if (event == "pin_change")
            attr->has_pin = to_lower_copy(pt.get<string>("has_pin", "false")) == "true";
        
        if (event == "start_print") {
            attr->printing_file = pt.get<string>("filename", "");
        }
        if (event == "start_print" || event == "sync_time_estimation") {
            attr->elapsed_time   = pt.get<float>("elapsed_time", 0);
            attr->start_time     = wxDateTime::Now().GetTicks() - static_cast<time_t>(attr->elapsed_time);
            attr->estimated_time = pt.get<string>("estimated_time", "");
        }
    
        if (event == "spool_data_change") {
            attr->has_nfc_spool = to_lower_copy(pt.get<string>("has_nfc_spool", "false")) == "true";
            attr->filament_color = to_lower_copy(pt.get<string>("filament_color", "unknown"));
        }
        if (event == "temperature_update") {
            attr->nozzle_temp        = pt.get<float>("ext_temp", 0);
            attr->target_nozzle_temp = pt.get<float>("ext_temp_set", 0);
            attr->bed_temp           = pt.get<float>("bed_temp", 0);
            attr->target_bed_temp    = pt.get<float>("bed_temp_set", 0);
        }
        if (event == "layer_change") {
            attr->current_layer = pt.get<int>("current", -1);
            attr->total_layers = pt.get<int>("total", -1);
        }

        if (event == "hello") { // gather up all the events up untill here.
            MachineEvent evt(EVT_MACHINE_OPEN, this, wxID_ANY); // ? get window id here ?; // ? get window id here ?
            evt.SetEventObject(this->m_evtHandler);
            wxPostEvent(this->m_evtHandler, evt);
        } else {
            MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, event, pt, this, wxID_ANY); // ? get window id here ?
            evt.SetEventObject(this->m_evtHandler);
            wxPostEvent(this->m_evtHandler, evt);
        }
    } catch(...) {
        BOOST_LOG_TRIVIAL(warning) << "Cannot parse machine message json.";
    }
}

void NetworkMachine::unloadFilament(const std::string& pin)
{
    request("filament_unload", pin);
    _push_notification(_L("Filament Unload"));
}

void NetworkMachine::sayHi()
{
    request("say_hi");
    _push_notification(_L("Say Hi"));
}

void NetworkMachine::cancel(const std::string& pin)
{
    request("cancel", pin);
    _push_notification(_L("Cancel"));
}

void NetworkMachine::pause(const std::string& pin)
{
    request("pause", pin);
    _push_notification(_L("Pause"));
}

void NetworkMachine::resume(const std::string& pin)
{
    request("resume", pin);
    _push_notification(_L("Resume"));
}

void NetworkMachine::togglePreheat(const std::string& pin)
{
    request("toggle_preheat", pin);
    _push_notification(_L("Toggle Preheat"));
}

void NetworkMachine::toggleLeds()
{
    request("toggle_leds");
    _push_notification(_L("Toggle Leds"));
}

void NetworkMachine::changeName(const char *new_name)
{
    BOOST_LOG_TRIVIAL(info) << "Changing device name from " << name << " to " << new_name;
    ptree pt; // construct root obj.
    pt.put("request", "change_name");
    pt.put("name", new_name);
    send(pt);
    _push_notification(_L("Change Name"));
}

void NetworkMachine::fw_update()
{
    request("fw_update");
    _push_notification(_L("Firmware Update"));
}

void NetworkMachine::set_bed_ready()
{
    request("set_bed_ready");
    _push_notification(_L("Set Bed Ready"));
}

void NetworkMachine::request(const std::string& command, const std::string& pin)
{
    ptree pt; // construct root obj.
    pt.put("request", command);
    if(!pin.empty()) {
        pt.put("pin", pin);
    }
    send(pt);
}

void NetworkMachine::send(ptree pt)
{
    stringstream ss;
    json_parser::write_json(ss, pt);
    std::lock_guard<std::mutex> lock(m_ws_mtx);
    if (!m_ws) {
        BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine - not connected, command dropped on machine [%1% - %2%].") % name % ip;
        return;
    }
    m_ws->send(ss.str()); // only posts to the io thread.
}

NetworkMachine::~NetworkMachine()
{
    delete attr;
    delete states;
    //delete m_ws;
    if (runnerThread.joinable())
        runnerThread.join();
    if (ftpThread.joinable())
        ftpThread.join();
}

void NetworkMachine::downloadAvatar()
{
    if (!m_running)
        return;

    // The download thread keeps its own reference, so the machine outlives it even if the
    // connection ends and the container entry is removed meanwhile.
    ZaxeDeviceCapabilities capabilities(this);
    if (capabilities.getSnapshotDownloadType() == ZaxeDeviceCapabilities::TransferType::FTP) {
        ftpThread = boost::thread(&NetworkMachine::ftpRun, shared_from_this());
    } else {
        ftpThread = boost::thread(&NetworkMachine::snapshotDownload, shared_from_this());
    }
    ftpThread.detach();
}

struct response {
    char *memory;
    size_t size;
};

static size_t mem_cb(void *contents, size_t size, size_t nmemb, void *userp)
{
    size_t realsize = size * nmemb;
    struct response *mem = static_cast<response*>(userp);

    void *ptr = realloc(mem->memory, mem->size + realsize + 1);
    if(!ptr) { /* out of memory! */
        BOOST_LOG_TRIVIAL(warning) << "Networkmachine - not enough memory (realloc returned NULL)";
        return 0;
    }

    mem->memory = static_cast<char*>(ptr);
    memcpy(&(mem->memory[mem->size]), contents, realsize);
    mem->size += realsize;
    mem->memory[mem->size] = 0;

    return realsize;
}

void NetworkMachine::ftpRun()
{
    std::lock_guard<std::mutex> guard(m_ftp_mtx);

    struct response chunk = {0};

    Http::tls_global_init();
    auto curl = curl_easy_init();

    if (!curl) return;

    std::string url = "ftp://" + ip + ":" + std::to_string(m_ftpPort) + "/snapshot.png";
    ::curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    ::curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mem_cb);
    ::curl_easy_setopt(curl, CURLOPT_WRITEDATA, static_cast<void*>(&chunk));
    ::curl_easy_setopt(curl, CURLOPT_VERBOSE, get_logging_level() >= 5);
    ::curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1);
    ::curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5);
    ::curl_easy_setopt(curl, CURLOPT_FAILONERROR, 0);
    auto res = curl_easy_perform(curl);

    if (CURLE_OK != res) {
        ::curl_easy_cleanup(curl);
        BOOST_LOG_TRIVIAL(warning) << boost::format("Networkmachine - Couldn't connect to machine [%1% - %2%] for downloading avatar.") % name % ip;
        return;
    }

    wxMemoryInputStream s (chunk.memory, chunk.size);
    m_avatar = wxBitmap(wxImage(s, wxBITMAP_TYPE_PNG));

    if (this->m_running && m_avatar.IsOk()) {
        wxCommandEvent evt(EVT_MACHINE_AVATAR_READY, wxID_ANY);
        evt.SetString(this->ip);
        evt.SetEventObject(this->m_evtHandler);
        wxPostEvent(this->m_evtHandler, evt);
    }
    ::curl_easy_cleanup(curl);
}

void NetworkMachine::snapshotDownload()
{
    std::lock_guard<std::mutex> guard(m_ftp_mtx);

    std::string  url  = "https://" + ip + ":" + std::to_string(m_snapshotPort) + "/snapshot";
    Slic3r::Http http = Http::get(url);
    http.header("accept", "image/png")
        .on_complete([this](std::string body, unsigned int status) {
            wxMemoryInputStream s(body.data(), body.size());
            m_avatar = wxBitmap(wxImage(s, wxBITMAP_TYPE_PNG));

            if (this->m_running && m_avatar.IsOk()) {
                wxCommandEvent evt(EVT_MACHINE_AVATAR_READY, wxID_ANY);
                evt.SetString(this->ip);
                evt.SetEventObject(this->m_evtHandler);
                wxPostEvent(this->m_evtHandler, evt);
            }
        })
        .on_error([this](std::string body, std::string error, unsigned status) {
            BOOST_LOG_TRIVIAL(info) << "download snapshot failed status:" << status << " error:" << error;
        })
        .perform();
}

size_t file_read_cb(char *buffer, size_t size, size_t nitems, void *userp)
{
    auto stream = reinterpret_cast<fs::ifstream*>(userp);

    try {
        stream->read(buffer, size * nitems);
    } catch (const std::exception &) {
        return CURL_READFUNC_ABORT;
    }
    return stream->gcount();
}

int xfercb(void *userp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    auto self = static_cast<NetworkMachine*>(userp);

    // A non-zero return makes curl abort the transfer (CURLE_ABORTED_BY_CALLBACK).
    if (self->isUploadCancelRequested())
        return 1;

    bool send_event = false;
    if (ultotal <= 0.0 && self->upload_progress_info->progress != 0) {
        self->upload_progress_info->progress         = 0;
        self->upload_progress_info->total_size       = "";
        self->upload_progress_info->transferred_size = "";
        send_event                                   = true;
    } else {
        int progress = (int) (((double) ulnow / (double) ultotal) * 100);
        if (progress == 0 || progress != self->upload_progress_info->progress) {
            auto size_formatted = [](auto completed_size_in_bytes, auto total_size_in_bytes) {
                const double B          = 1.0;
                const double KB         = B * 1024.0;
                const double MB         = KB * 1024.0;
                const double GB         = MB * 1024.0;
                double       _completed = static_cast<double>(completed_size_in_bytes);
                double       _total     = static_cast<double>(total_size_in_bytes);
                double       unit_size  = B;
                std::string  unit       = "B";
                if (total_size_in_bytes >= GB) {
                    unit_size = GB;
                    unit      = "GB";
                } else if (total_size_in_bytes >= MB) {
                    unit_size = MB;
                    unit      = "MB";
                } else if (total_size_in_bytes >= KB) {
                    unit_size = KB;
                    unit      = "KB";
                }
                std::ostringstream c_oss;
                c_oss << std::fixed << std::setprecision(2) << static_cast<double>(_completed) / unit_size << " " << unit;
                auto               completed_str = c_oss.str();
                std::ostringstream t_oss;
                t_oss << std::fixed << std::setprecision(2) << static_cast<double>(_total) / unit_size << " " << unit;
                auto total_str = t_oss.str();
                return std::make_pair(completed_str, total_str);
            }(ulnow, ultotal);

            double upload_speed = 0.0;
            curl_easy_getinfo(self->curl_handle, CURLINFO_SPEED_UPLOAD, &upload_speed);
            auto speed_formatted = [](auto speed) {
                std::ostringstream speed_oss;
                const double       KBps       = 1024.0;
                const double       MBps       = KBps * 1024.0;
                std::string        speed_unit = "B/s";
                if (speed >= MBps) {
                    speed /= MBps;
                    speed_unit = "MB/s";
                } else if (speed >= KBps) {
                    speed /= KBps;
                    speed_unit = "KB/s";
                }
                speed_oss << std::fixed << std::setprecision(2) << speed << " " << speed_unit;
                return speed_oss.str();
            }(upload_speed);

            self->upload_progress_info->progress         = progress;
            self->upload_progress_info->total_size       = size_formatted.second;
            self->upload_progress_info->transferred_size = size_formatted.first;
            self->upload_progress_info->transfer_speed   = speed_formatted;
            send_event                                   = true;
        }

        if (send_event) {
            // The machine may be gone by the time the GUI thread runs this.
            GUI::wxGetApp().CallAfter([weak_self = self->weak_from_this()]() {
                auto machine = weak_self.lock();
                if (!machine)
                    return;
                MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "upload_progress", {}, machine.get(), wxID_ANY);
                evt.SetEventObject(machine->m_evtHandler);
                wxPostEvent(machine->m_evtHandler, evt);
            });
        }
    }
    return 0;
}

void NetworkMachine::uploadHTTP(const char* filename, const char* uploadAs)
{
    BOOST_LOG_TRIVIAL(info) << __func__ << ": filename: " << filename << " upload as: " << uploadAs;
    
    // Check if file exists
    fs::path path = fs::path(filename);
    if (!fs::exists(path)) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": File does not exist: " << filename;
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("File not found.").ToStdString());
        return;
    }
    
    xfercb(this, 0.0, 0.0, 0.0, 0.0);
    states->uploading_zaxe_file = true;
    bool        aborted         = false;
    std::string url             = "http://" + ip + "/upload.cgi:" + std::to_string(m_httpPort);
    auto        http            = Http::post(std::move(url));
    http.form_add_file("file", filename, uploadAs)
        .on_complete([&](std::string body, unsigned status) {
            states->uploading_zaxe_file = false;
            MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "upload_done", {}, this, wxID_ANY);
            evt.SetEventObject(this->m_evtHandler);
            wxPostEvent(this->m_evtHandler, evt);
        })
        .on_error([&](std::string body, std::string error, unsigned status) {
            states->uploading_zaxe_file = false;
            MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "upload_done", {}, this, wxID_ANY);
            evt.SetEventObject(this->m_evtHandler);
            wxPostEvent(this->m_evtHandler, evt);
            BOOST_LOG_TRIVIAL(error) << boost::format("%1%: Error uploading file: %2%, HTTP %3%, "
                                                      "body: `%4%`") %
                                            name % error % status % body;
        })
        .on_progress([&](Http::Progress progress, bool& cancel) {
            if (xfercb(static_cast<void *>(this), progress.dltotal, progress.dlnow, progress.ultotal, progress.ulnow) != 0) {
                cancel  = true;
                aborted = true;
            }
        })
        .perform_sync();

    // A cancelled request calls neither on_complete nor on_error.
    if (aborted)
        onUploadCancelled();
}

void NetworkMachine::uploadFTP(const char *filename, const std::string& pin, const char *uploadAs)
{
    BOOST_LOG_TRIVIAL(info) << __func__ << ": filename: " << filename << " upload as: " << uploadAs;
    
    // Check if file exists
    fs::path path = fs::path(filename);
    if (!fs::exists(path)) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": File does not exist: " << filename;
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("File not found.").ToStdString());
        return;
    }
    
    Http::tls_global_init();
    if (curl_handle) {
        ::curl_easy_reset(curl_handle);
    } else {
        curl_handle = ::curl_easy_init();
    }

    if (!curl_handle) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to initialize CURL handle";
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Print cannot be started, internal error.").ToStdString());
        return;
    }

    states->uploading_zaxe_file = true;
    xfercb(this, 0.0, 0.0, 0.0, 0.0);

    boost::system::error_code ec;
    boost::uintmax_t filesize = file_size(path, ec);
    std::unique_ptr<fs::ifstream> putFile;

    if (ec) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to get file size: " << ec.message();
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Cannot read file.").ToStdString());
        states->uploading_zaxe_file = false;
        ::curl_easy_cleanup(curl_handle);
        curl_handle = nullptr;
        return;
    }

    putFile = std::make_unique<fs::ifstream>(path, ios_base::in | ios_base::binary);
    if (!putFile->is_open()) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to open file: " << filename;
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Cannot open file.").ToStdString());
        states->uploading_zaxe_file = false;
        ::curl_easy_cleanup(curl_handle);
        curl_handle = nullptr;
        return;
    }
    
    ::curl_easy_setopt(curl_handle, CURLOPT_READDATA, (void *) (putFile.get()));
    ::curl_easy_setopt(curl_handle, CURLOPT_INFILESIZE, filesize);

    std::string pFilename = *uploadAs ? uploadAs : path.filename().string();
    char *encodedFilename = ::curl_easy_escape(curl_handle, pFilename.c_str(), pFilename.length());

    std::string url = "ftp://" + ip + ":" + std::to_string(m_ftpPort) + "/" + std::string(encodedFilename);
    ::curl_easy_setopt(curl_handle, CURLOPT_USERNAME, "zaxe");
    ::curl_easy_setopt(curl_handle, CURLOPT_PASSWORD, pin.c_str());
    ::curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
    ::curl_easy_setopt(curl_handle, CURLOPT_READFUNCTION, file_read_cb);
    ::curl_easy_setopt(curl_handle, CURLOPT_UPLOAD, 1L);
    ::curl_easy_setopt(curl_handle, CURLOPT_NOPROGRESS, 0L);
    ::curl_easy_setopt(curl_handle, CURLOPT_VERBOSE, get_logging_level() >= 5);
    ::curl_easy_setopt(curl_handle, CURLOPT_XFERINFOFUNCTION, xfercb);
    ::curl_easy_setopt(curl_handle, CURLOPT_PROGRESSDATA, static_cast<void *>(this));
    ::curl_easy_setopt(curl_handle, CURLOPT_FTP_USE_EPSV, 0L);

    if ( ! attr->is_none_TLS) {
        ::curl_easy_setopt(curl_handle, CURLOPT_USE_SSL, CURLUSESSL_CONTROL);
        ::curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
        ::curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYHOST, 0L);
        ::curl_easy_setopt(curl_handle, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
#ifndef __WINDOWS__
        ::curl_easy_setopt(curl_handle, CURLOPT_SSL_CIPHER_LIST, "AES256-GCM-SHA384");
#endif
    }
    auto res = curl_easy_perform(curl_handle);
    if (res == CURLE_ABORTED_BY_CALLBACK && isUploadCancelRequested()) {
        onUploadCancelled();
    } else if (CURLE_OK != res) {
        BOOST_LOG_TRIVIAL(warning) << boost::format(
                                          "Networkmachine - Couldn't connect to machine [%1% - %2%] for uploading print. ERROR_CODE: %3%") %
                                          name % ip % res;
        GUI::wxGetApp().plater()->get_notification_manager()->push_notification(GUI::NotificationType::CustomNotification,
                                                                           GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                                                           _L("Print cannot be started, internal error.").ToStdString());

        states->uploading_zaxe_file = false;
        MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "states_update", {}, this, wxID_ANY);
        evt.SetEventObject(this->m_evtHandler);
        wxPostEvent(this->m_evtHandler, evt);
    } else {
        states->uploading_zaxe_file = false;
        MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "upload_done", {}, this, wxID_ANY);
        evt.SetEventObject(this->m_evtHandler);
        wxPostEvent(this->m_evtHandler, evt);
    }

    // Cleanup resources
    if (encodedFilename) {
        ::curl_free(encodedFilename);
    }
    ::curl_easy_cleanup(curl_handle);
    curl_handle = nullptr;
}

void NetworkMachine::uploadHTTPS(const char *filename, const std::string& pin, const char *uploadAs)
{
    BOOST_LOG_TRIVIAL(info) << __func__ << ": filename: " << filename << " upload as: " << uploadAs;
    
    // Check if file exists
    fs::path path = fs::path(filename);
    if (!fs::exists(path)) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": File does not exist: " << filename;
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("File not found.").ToStdString());
        return;
    }
    
    Http::tls_global_init();
    if (curl_handle) {
        ::curl_easy_reset(curl_handle);
    } else {
        curl_handle = ::curl_easy_init();
    }

    if (!curl_handle) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to initialize CURL handle";
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Print cannot be started, internal error.").ToStdString());
        return;
    }

    states->uploading_zaxe_file = true;
    xfercb(this, 0.0, 0.0, 0.0, 0.0);

    boost::system::error_code ec;
    boost::uintmax_t filesize = file_size(path, ec);
    
    if (ec) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to get file size: " << ec.message();
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Cannot read file.").ToStdString());
        states->uploading_zaxe_file = false;
        ::curl_easy_cleanup(curl_handle);
        curl_handle = nullptr;
        return;
    }
    
    std::vector<char> fileData;
    std::ifstream file(path.string(), std::ios::binary);
    if (!file.is_open()) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Failed to open file: " << filename;
        GUI::wxGetApp()
            .plater()
            ->get_notification_manager()
            ->push_notification(GUI::NotificationType::CustomNotification,
                                GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                _L("Cannot open file.").ToStdString());
        states->uploading_zaxe_file = false;
        ::curl_easy_cleanup(curl_handle);
        curl_handle = nullptr;
        return;
    }
    
    fileData.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();

    std::string pFilename = *uploadAs ? uploadAs : path.filename().string();
    char *encodedFilename = ::curl_easy_escape(curl_handle, pFilename.c_str(), pFilename.length());

    std::string url = "https://" + ip + ":" + std::to_string(m_httpsPort) + "/upload/" + std::string(encodedFilename);
    
    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/octet-stream");
    headers = curl_slist_append(headers, "Expect:");

    std::string user_pwd = "zaxe:" + pin;
    
    ::curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
    ::curl_easy_setopt(curl_handle, CURLOPT_USERPWD, user_pwd.c_str());
    ::curl_easy_setopt(curl_handle, CURLOPT_POST, 1L);
    ::curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
    ::curl_easy_setopt(curl_handle, CURLOPT_POSTFIELDS, fileData.data());
    ::curl_easy_setopt(curl_handle, CURLOPT_POSTFIELDSIZE, fileData.size());
    ::curl_easy_setopt(curl_handle, CURLOPT_NOPROGRESS, 0L);
    ::curl_easy_setopt(curl_handle, CURLOPT_VERBOSE, get_logging_level() >= 5);
    ::curl_easy_setopt(curl_handle, CURLOPT_XFERINFOFUNCTION, xfercb);
    ::curl_easy_setopt(curl_handle, CURLOPT_PROGRESSDATA, static_cast<void *>(this));
    ::curl_easy_setopt(curl_handle, CURLOPT_USE_SSL, CURLUSESSL_ALL);
    ::curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
    ::curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYHOST, 0L);
    ::curl_easy_setopt(curl_handle, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);

    auto res = curl_easy_perform(curl_handle);
    if (res == CURLE_ABORTED_BY_CALLBACK && isUploadCancelRequested()) {
        onUploadCancelled();
    } else {
        if (CURLE_OK != res) {
            BOOST_LOG_TRIVIAL(warning) << boost::format(
                                              "Networkmachine - Couldn't connect to server [%1% - %2%] for uploading print. ERROR_CODE: %3%") %
                                              name % ip % res;
            GUI::wxGetApp().plater()->get_notification_manager()->push_notification(GUI::NotificationType::CustomNotification,
                                                                               GUI::NotificationManager::NotificationLevel::WarningNotificationLevel,
                                                                               _L("Print cannot be started, internal error.").ToStdString());
        }

        states->uploading_zaxe_file = false;
        MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, (res == CURLE_OK) ? "upload_done" : "states_update", {}, this, wxID_ANY);
        evt.SetEventObject(this->m_evtHandler);
        wxPostEvent(this->m_evtHandler, evt);
    }
    
    // Cleanup resources
    if (headers) {
        curl_slist_free_all(headers);
    }
    if (encodedFilename) {
        ::curl_free(encodedFilename);
    }
    ::curl_easy_cleanup(curl_handle);
    curl_handle = nullptr;
}

void NetworkMachine::upload(const char* filename, const std::string& pin, const char* uploadAs)
{
    // Cleared before the card shows the upload (and its cancel button), so an earlier cancel
    // request cannot stop this upload.
    m_cancel_upload = false;
    switch (ZaxeDeviceCapabilities(this).getUploadType()) {
    case ZaxeDeviceCapabilities::TransferType::HTTP: uploadHTTP(filename, uploadAs); break;
    case ZaxeDeviceCapabilities::TransferType::HTTPS: uploadHTTPS(filename, pin, uploadAs); break;
    case ZaxeDeviceCapabilities::TransferType::FTP: uploadFTP(filename, pin, uploadAs); break;
    }
}

void NetworkMachine::cancelUpload()
{
    if (!states->uploading_zaxe_file)
        return;
    BOOST_LOG_TRIVIAL(info) << boost::format("Networkmachine - Upload cancel requested on machine [%1% - %2%].") % name % ip;
    m_cancel_upload = true;
}

void NetworkMachine::onUploadCancelled()
{
    // The transfer was aborted and its connection closed by curl; the printer gets no
    // upload_done from here, so nothing starts a print on its behalf.
    BOOST_LOG_TRIVIAL(info) << boost::format("Networkmachine - Upload cancelled on machine [%1% - %2%].") % name % ip;
    states->uploading_zaxe_file = false;
    upload_progress_info->progress = 0;

    GUI::wxGetApp().CallAfter([]() {
        GUI::wxGetApp().plater()->get_notification_manager()->push_notification(GUI::NotificationType::CustomNotification,
                                                                           GUI::NotificationManager::NotificationLevel::RegularNotificationLevel,
                                                                           _L("Sending Cancel").ToStdString());
    });

    MachineNewMessageEvent evt(EVT_MACHINE_NEW_MESSAGE, "states_update", {}, this, wxID_ANY);
    evt.SetEventObject(this->m_evtHandler);
    wxPostEvent(this->m_evtHandler, evt);
}

NetworkMachineContainer::NetworkMachineContainer() {}

NetworkMachineContainer::~NetworkMachineContainer() {
    boost::lock_guard<boost::mutex> maplock(m_mtx);
    for (auto& it : m_machineMap)
        m_machineMap[it.first]->shutdown(); // shutdown each before clearing.
    m_machineMap.clear();
}

shared_ptr<NetworkMachine> NetworkMachineContainer::addMachine(string ip, int port, string name)
{
    boost::lock_guard<boost::mutex> maplock(m_mtx);
    // If we have it already with the same ip, - do nothing.
    if (m_machineMap.find(string(ip)) != m_machineMap.end()) return nullptr;
    BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineContainer - Trying to connect machine: [%1% - %2%].") % name % ip;
    auto nm = make_shared<NetworkMachine>(ip, port, name, this);
    // boost::thread stores a copy of nm, so the detached thread keeps the machine alive until run() returns.
    nm->runnerThread = boost::thread(&NetworkMachine::run, nm);
    nm->runnerThread.detach();
    m_machineMap[ip] = nm; // Hold this for the carousel.

    return nm;
}

void NetworkMachineContainer::removeMachine(string ip, const NetworkMachine* expected)
{
    shared_ptr<NetworkMachine> nm;
    {
        boost::lock_guard<boost::mutex> maplock(m_mtx);
        auto it = m_machineMap.find(ip);
        if (it == m_machineMap.end()) return;
        if (expected && it->second.get() != expected) return; // a newer connection owns this ip.
        nm = it->second;
        m_machineMap.erase(it);
    }
    nm->shutdown();
    retire(nm);
}

shared_ptr<NetworkMachine> NetworkMachineContainer::findMachine(const NetworkMachine* nm)
{
    boost::lock_guard<boost::mutex> maplock(m_mtx);
    for (const auto& it : m_machineMap)
        if (it.second.get() == nm)
            return it.second;
    return nullptr;
}

size_t NetworkMachineContainer::removeFinishedMachines()
{
    std::vector<shared_ptr<NetworkMachine>> finished;
    {
        boost::lock_guard<boost::mutex> maplock(m_mtx);
        for (auto it = m_machineMap.begin(); it != m_machineMap.end();) {
            if (it->second->isFinished()) {
                finished.push_back(it->second);
                it = m_machineMap.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& nm : finished) {
        BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineContainer - Dropping finished connection: [%1% - %2%].") % nm->name % nm->ip;
        nm->shutdown();
        retire(nm);
    }
    return finished.size();
}

void NetworkMachineContainer::retire(shared_ptr<NetworkMachine> nm)
{
    // Events already posted by this machine (MachineEvent / MachineNewMessageEvent) carry a raw
    // NetworkMachine pointer and may still be queued on this handler. CallAfter queues behind
    // them on the same handler, so the last container-side reference is dropped only after they
    // have been processed. The runner thread holds its own reference while it is still running.
    CallAfter([nm]() {});
}
} // namespace Slic3r
