#include "NetworkMachineManager.hpp"
#include "GUI_App.hpp"
#include "MainFrame.hpp" // for wxGetApp().app_config
#include "I18N.hpp"
#include "libslic3r/Utils.hpp"
#include "ZaxeDevice.hpp"
#include "PartPlate.hpp"
#include "NotificationManager.hpp"
#include "../Utils/ASCIIFolding.hpp"
#include <regex>

#include <wx/stdpaths.h>

namespace Slic3r::GUI {

// Comprehensive filename sanitization for cross-platform compatibility
// Handles Turkish characters and other Unicode characters properly
static std::string sanitize_filename_unicode(const std::string &filename) {
    if (filename.empty()) {
        return filename;
    }
    
    // First normalize Unicode characters (NFC normalization)
    std::string normalized = normalize_utf8_nfc(filename.c_str());
    
    // Convert Unicode characters to ASCII equivalents (handles Turkish characters)
    std::string ascii_converted = fold_utf8_to_ascii(normalized, true);
    
    // Remove or replace problematic characters for filesystems
    const std::regex special_chars("[/\\\\:*?\"<>|\\x00-\\x1f]");
    std::string sanitized = std::regex_replace(ascii_converted, special_chars, "_");
    
    // Remove leading/trailing spaces and dots (Windows restriction)
    sanitized = std::regex_replace(sanitized, std::regex("^[\\s.]+|[\\s.]+$"), "");
    
    // Replace multiple consecutive underscores with single underscore
    sanitized = std::regex_replace(sanitized, std::regex("_+"), "_");
    
    // Remove leading/trailing underscores
    sanitized = std::regex_replace(sanitized, std::regex("^_+|_+$"), "");
    
    // Ensure the filename is not empty after sanitization
    if (sanitized.empty()) {
        sanitized = "untitled";
    }
    
    // Limit filename length (255 characters is safe for most filesystems)
    if (sanitized.length() > 255) {
        sanitized = sanitized.substr(0, 255);
        // Remove trailing incomplete characters
        while (!sanitized.empty() && (sanitized.back() & 0xC0) == 0x80) {
            sanitized.pop_back();
        }
    }
    
    return sanitized;
}

NetworkMachineManager::NetworkMachineManager(wxWindow* parent, wxSize size)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, size)
    , broadcast_receiver(std::make_unique<BroadcastReceiver>())
    , network_machine_container(std::make_unique<NetworkMachineContainer>())

{
#ifdef __WINDOWS__
    SetDoubleBuffered(true);
#endif

    SetBackgroundColour(*wxWHITE);

    auto filter_area  = createFilterArea();
    auto warning_area = createWarningArea();
    scrolled_area     = createScrolledArea();

    auto sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(filter_area, 0, wxEXPAND | wxTOP, FromDIP(10));
    sizer->Add(warning_area, 0, wxEXPAND | wxTOP, FromDIP(25));
    sizer->Add(scrolled_area, 1, wxEXPAND);

    SetSizer(sizer);
    Layout();

    network_machine_container->Bind(EVT_MACHINE_OPEN, &NetworkMachineManager::onMachineOpen, this);
    network_machine_container->Bind(EVT_MACHINE_CLOSE, &NetworkMachineManager::onMachineClose, this);
    network_machine_container->Bind(EVT_MACHINE_NEW_MESSAGE, &NetworkMachineManager::onMachineMessage, this);
    network_machine_container->Bind(EVT_MACHINE_AVATAR_READY, &NetworkMachineManager::onMachineAvatarReady, this);

    broadcast_receiver->Bind(EVT_BROADCAST_RECEIVED, &NetworkMachineManager::onBroadcastReceived, this);

    for (const auto& ip : wxGetApp().app_config->get_custom_ips()) {
        BOOST_LOG_TRIVIAL(info) << "Found custom ip: " << ip;
        addMachine(ip, 9294, "Zaxe (m.)");
    }

    // Discovery watchdog: re-binds a silent receiver and retries lost connections.
    last_broadcast_time = std::chrono::steady_clock::now();
    discovery_timer.SetOwner(this);
    Bind(wxEVT_TIMER, &NetworkMachineManager::onDiscoveryTimer, this, discovery_timer.GetId());
    discovery_timer.Start(30 * 1000);
}

NetworkMachineManager::~NetworkMachineManager() { discovery_timer.Stop(); }

void NetworkMachineManager::onDiscoveryTimer(wxTimerEvent& event)
{
    // Printers broadcast every few seconds; a long silence (or a failed bind) usually means the
    // socket went stale after sleep/wake or a network change.
    if (!broadcast_receiver->isOk() || std::chrono::steady_clock::now() - last_broadcast_time >= std::chrono::seconds(60)) {
        restartBroadcastReceiver();
    }
    network_machine_container->removeFinishedMachines();
    connectCustomIPs();
}

void NetworkMachineManager::refresh()
{
    BOOST_LOG_TRIVIAL(info) << "NetworkMachineManager - Refreshing printer discovery.";
    restartBroadcastReceiver();
    network_machine_container->removeFinishedMachines();
    connectCustomIPs();
}

void NetworkMachineManager::restartBroadcastReceiver()
{
    broadcast_receiver->restart();
    last_broadcast_time = std::chrono::steady_clock::now();
}

void NetworkMachineManager::connectCustomIPs()
{
    // The container ignores ips that are already connected or still connecting.
    for (const auto& ip : wxGetApp().app_config->get_custom_ips()) {
        addMachine(ip, 9294, "Zaxe (m.)");
    }
}

wxPanel* NetworkMachineManager::createFilterArea()
{
    auto panel = new wxPanel(this);
    panel->SetBackgroundColour(*wxWHITE);

    auto modify_button_color = [](Button* b, bool is_active) {
        wxString active_fg         = "#FFFFFF";
        wxString inactive_fg       = "#98A2B3";
        wxString inactive_hover_fg = "#36BFFA";
        wxString active_bg         = "#009ADE";
        wxString inactive_bg       = "#F2F4F7";

        StateColor active_text_fg(std::pair<wxColour, int>(active_fg, StateColor::Disabled),
                                  std::pair<wxColour, int>(active_fg, StateColor::Pressed),
                                  std::pair<wxColour, int>(active_fg, StateColor::Hovered),
                                  std::pair<wxColour, int>(active_fg, StateColor::Normal));

        StateColor inactive_text_fg(std::pair<wxColour, int>(inactive_fg, StateColor::Disabled),
                                    std::pair<wxColour, int>(inactive_fg, StateColor::Pressed),
                                    std::pair<wxColour, int>(inactive_hover_fg, StateColor::Hovered),
                                    std::pair<wxColour, int>(inactive_fg, StateColor::Normal));

        b->SetBackgroundColor(is_active ? active_bg : inactive_bg);
        b->SetBorderColor(is_active ? active_bg : inactive_bg);
        b->SetTextColor(is_active ? active_text_fg : inactive_text_fg);
    };

    auto create_filter_button = [=](const wxString& label, bool is_active, auto cb) {
        auto* b = new Button(panel, label);
        b->SetMaxSize(wxSize(-1, FromDIP(25)));
        b->SetCornerRadius(FromDIP(11));
        modify_button_color(b, is_active);
        b->Bind(wxEVT_BUTTON, cb);
        return b;
    };

    available_btn = create_filter_button(_L("Available"), false, [=](auto& e) {
        filter_state = FilterState::SHOW_AVAILABLE;
        modify_button_color(available_btn, true);
        modify_button_color(busy_btn, false);
        modify_button_color(all_btn, false);
        applyFilters();
    });
    busy_btn      = create_filter_button(_L("Busy"), false, [=](auto& e) {
        filter_state = FilterState::SHOW_BUSY;
        modify_button_color(available_btn, false);
        modify_button_color(busy_btn, true);
        modify_button_color(all_btn, false);
        applyFilters();
    });
    all_btn       = create_filter_button(_L("All"), true, [=](auto& e) {
        filter_state = FilterState::SHOW_ALL;
        modify_button_color(available_btn, false);
        modify_button_color(busy_btn, false);
        modify_button_color(all_btn, true);
        applyFilters();
    });

    auto btn_sizer = new wxBoxSizer(wxHORIZONTAL);
    btn_sizer->AddStretchSpacer(1);
    btn_sizer->Add(available_btn, 5, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(5));
    btn_sizer->Add(busy_btn, 5, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(5));
    btn_sizer->Add(all_btn, 5, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(5));
    btn_sizer->AddStretchSpacer(1);

    search_ctrl = new TextInput(panel, "", "", "zaxe_search", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE, FromDIP(24));
    search_ctrl->SetCornerRadius(FromDIP(10));
    auto gray100 = wxColor("#F2F4F7");
    search_ctrl->SetBackgroundColor(std::make_pair(gray100, (int) StateColor::Normal));
    search_ctrl->GetTextCtrl()->SetBackgroundColour(gray100);
    search_ctrl->GetTextCtrl()->SetMaxLength(50);
    search_ctrl->GetTextCtrl()->SetHint(_L("Search printer, nozzle, material, ip address..."));
    wxGetApp().UpdateDarkUI(search_ctrl);
    wxGetApp().UpdateDarkUI(search_ctrl->GetTextCtrl());
    search_ctrl->GetTextCtrl()->Bind(wxEVT_TEXT, [&](auto& evt) {
        applyFilters();
        evt.Skip();
    });

    // Refresh button: re-runs printer discovery.
    refresh_btn = new Button(panel, wxEmptyString, "zaxe_refresh_blue", 0, 14);
    refresh_btn->SetPaddingSize(FromDIP(wxSize(5, 5)));
    refresh_btn->SetMinSize(FromDIP(wxSize(24, 24)));
    refresh_btn->SetMaxSize(FromDIP(wxSize(24, 24)));
    refresh_btn->SetCornerRadius(FromDIP(10));
    refresh_btn->SetBackgroundColor(StateColor(std::pair<wxColour, int>(wxColour("#E4E7EC"), StateColor::Pressed),
                                               std::pair<wxColour, int>(wxColour("#E4E7EC"), StateColor::Hovered),
                                               std::pair<wxColour, int>(gray100, StateColor::Normal)));
    refresh_btn->SetBorderColor(StateColor(std::pair<wxColour, int>(wxColour("#009ADE"), StateColor::Hovered),
                                           std::pair<wxColour, int>(gray100, StateColor::Normal)));
    refresh_btn->SetToolTip(_L("Refresh"));
    wxGetApp().UpdateDarkUI(refresh_btn);
    refresh_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { refresh(); });

    auto search_sizer = new wxBoxSizer(wxHORIZONTAL);
    search_sizer->AddStretchSpacer(1);
    search_sizer->Add(search_ctrl, 13);
    search_sizer->Add(refresh_btn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(5));
    search_sizer->AddStretchSpacer(1);

    auto sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(btn_sizer, 1, wxEXPAND);
    sizer->Add(search_sizer, 1, wxEXPAND | wxTOP, FromDIP(5));

    panel->SetSizer(sizer);
    panel->Layout();

    return panel;
}

wxPanel* NetworkMachineManager::createWarningArea()
{
    auto panel = new wxPanel(this);

    auto no_device_found_txt = new wxStaticText(panel, wxID_ANY, _L("Can not find a Zaxe on the network"), wxDefaultPosition, wxDefaultSize);
    wxGetApp().UpdateDarkUI(no_device_found_txt);

    wxFont label_font = wxGetApp().normal_font();
    label_font.SetPointSize(14);
    no_device_found_txt->SetFont(label_font);

    auto warning_icon     = create_scaled_bitmap("zaxe_no_connection", panel, 48);
    auto warning_icon_bmp = new wxStaticBitmap(panel, wxID_ANY, warning_icon, wxDefaultPosition, wxDefaultSize);

    warning_sizer = new wxBoxSizer(wxVERTICAL);
    warning_sizer->Add(warning_icon_bmp, 0, wxALIGN_CENTER | wxALL, 5);
    warning_sizer->Add(no_device_found_txt, 0, wxALIGN_CENTER | wxALL, 1);
    warning_sizer->Show(device_map.empty());

    panel->SetSizer(warning_sizer);
    panel->Layout();

    return panel;
}

wxPanel* NetworkMachineManager::createScrolledArea()
{
    auto panel = new wxScrolled<wxPanel>(this);

    auto sizer = new wxBoxSizer(wxVERTICAL);

    panel->SetSizer(sizer);
    panel->SetScrollRate(0, 15);
    panel->SetVirtualSize(sizer->GetSize());

    panel->Layout();

    return panel;
}

void NetworkMachineManager::enablePrintNowButton(bool enable)
{
    for (auto& [ip, dev] : device_map) {
        if (!dev)
            continue;
        dev->onPrintButtonStateChanged(enable, archive);
    }

    print_enable = enable;
}

void NetworkMachineManager::onBroadcastReceived(wxCommandEvent& event)
{
    last_broadcast_time = std::chrono::steady_clock::now();

    std::stringstream jsonStream;
    jsonStream.str(std::string(event.GetString().utf8_str().data())); // wxString to std::string

    boost::property_tree::ptree pt; // construct root obj.
    try {
        // Parse inside try: a malformed datagram must not throw into the event loop.
        boost::property_tree::read_json(jsonStream, pt);
        this->addMachine(pt.get<std::string>("ip"), pt.get<int>("port"), pt.get<std::string>("id"));
    } catch (std::exception ex) {
        BOOST_LOG_TRIVIAL(warning) << boost::format("Cannot parse broadcast message json: [%1%].") % ex.what();
    }
}

void NetworkMachineManager::addMachine(std::string ip, int port, std::string id)
{
    auto machine = network_machine_container->addMachine(ip, port, id);
}

void NetworkMachineManager::onMachineOpen(MachineEvent& event)
{
    // Now we can add this to UI.
    if (!event.nm) {
        return;
    }
    // Only trust the pointer if it is still a container entry (it may have been removed while this
    // event was queued); the card then shares ownership of the machine.
    auto machine = network_machine_container->findMachine(event.nm);
    if (!machine) {
        return;
    }
    auto existing = device_map.find(machine->ip);
    if (existing != device_map.end()) {
        if (!existing->second || existing->second->machine() == machine) {
            return; // already shown.
        }
        // A card left over from an earlier connection to this ip: replace it. The old card owns
        // its own machine reference, so deleting it is safe.
        if (dragging_zaxe_device == existing->second) {
            dragging_zaxe_device = nullptr;
        }
        delete existing->second;
        device_map.erase(existing);
    }

    BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineManager - Connected to machine: [%1% - %2%].") % event.nm->name % event.nm->ip;

    Freeze();
    auto zd = new ZaxeDevice(machine, scrolled_area);
    zd->onPrintButtonStateChanged(print_enable, archive);
    device_map[event.nm->ip] = zd;
    if (!selected_ip.empty() && machine->ip == selected_ip) {
        // The selected printer reconnected: keep it selected.
        selected_machine = machine;
        zd->setSelected(true);
    }
    applyFilters();
    warning_sizer->Show(device_map.empty());
    scrolled_area->GetSizer()->Add(zd, 0, wxEXPAND | wxALL, FromDIP(5));
    Thaw();

    scrolled_area->Layout();
    scrolled_area->FitInside();
    Layout();

    zd->Bind(wxEVT_LEFT_DOWN, [&, _zd = zd](auto& event) {
        dragging_zaxe_device = _zd;

        if (dragging_zaxe_device) {
            CaptureMouse();
        }
        event.Skip();
    });

    Bind(wxEVT_MOTION, [&](auto& event) {
        if (!dragging_zaxe_device || !dragging_zaxe_device->GetParent() || !HasCapture()) {
            return;
        }

        if (event.Dragging()) {
            auto win_style = dragging_zaxe_device->GetWindowStyle();
            if (!(win_style & wxBORDER_THEME)) {
                dragging_zaxe_device->SetWindowStyle(win_style | wxBORDER_THEME);
                scrolled_area->Layout();
                scrolled_area->FitInside();
                Layout();
            }

            wxPoint mouse_pos = wxGetMousePosition();
            for (size_t i = 0; i < scrolled_area->GetSizer()->GetItemCount(); ++i) {
                wxSizerItem* sizer_item = scrolled_area->GetSizer()->GetItem(i);
                if (!sizer_item || !sizer_item->IsShown() || !sizer_item->GetWindow()) {
                    continue;
                }

                wxWindow* item      = sizer_item->GetWindow();
                wxRect    item_rect = item->GetScreenRect();

                if (item == dragging_zaxe_device) {
                    continue;
                }

                if (item_rect.Contains(mouse_pos)) {
                    scrolled_area->GetSizer()->Detach(dragging_zaxe_device);
                    scrolled_area->GetSizer()->Insert(i, dragging_zaxe_device, 0, wxALL | wxEXPAND, 5);
                    scrolled_area->Layout();
                    scrolled_area->FitInside();
                    Layout();
                    break;
                }
            }
        }
        event.Skip();
    });

    Bind(wxEVT_LEFT_UP, [&](auto& event) {
        if (HasCapture()) {
            ReleaseMouse();
        }
        if (dragging_zaxe_device) {
            auto win_style = dragging_zaxe_device->GetWindowStyle();
            dragging_zaxe_device->SetWindowStyle(win_style & ~wxBORDER_THEME);
            Refresh();
        }

        dragging_zaxe_device = nullptr;
        event.Skip();
    });
}

void NetworkMachineManager::onMachineClose(MachineEvent& event)
{
    if (!event.nm) {
        return;
    }

    // Find the machine by pointer (no dereference) and hold it for this handler: deleting its card
    // below may drop the last other reference. Unknown pointer = stale event, machine already gone.
    std::shared_ptr<NetworkMachine> machine;
    if (ZaxeDevice* card = findCard(event.nm)) {
        machine = card->machine();
    } else {
        machine = network_machine_container->findMachine(event.nm);
    }
    if (!machine) {
        return;
    }

    auto it = device_map.find(machine->ip);
    if (it == device_map.end() || (it->second && it->second->machine() != machine)) {
        // The connection failed or closed before "hello", so there is no card (or the card at this
        // ip belongs to a newer connection). The container entry still has to go, otherwise this
        // ip is never tried again in this session.
        BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineManager - Connection failed: [%1% - %2%].") % machine->name % machine->ip;
        network_machine_container->removeMachine(machine->ip, machine.get());
        return;
    }

    if (it->second) {
        if (dragging_zaxe_device == it->second) {
            dragging_zaxe_device = nullptr;
        }
        delete it->second;
        it->second = nullptr;
    }

    if (device_map.erase(machine->ip) == 0) {
        return;
    }

    BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineManager - Closing machine: [%1% - %2%].") % machine->name % machine->ip;
    network_machine_container->removeMachine(machine->ip, machine.get());
    warning_sizer->Show(device_map.empty());

    scrolled_area->Layout();
    scrolled_area->FitInside();
    Layout();
}

void NetworkMachineManager::removeMachine(const std::string& ip)
{
    auto it = device_map.find(ip);
    if (it != device_map.end()) {
        if (dragging_zaxe_device == it->second) {
            dragging_zaxe_device = nullptr;
        }
        delete it->second;
        device_map.erase(it);

        warning_sizer->Show(device_map.empty());
        scrolled_area->Layout();
        scrolled_area->FitInside();
        Layout();
    }

    BOOST_LOG_TRIVIAL(info) << boost::format("NetworkMachineManager - Removing machine: [%1%].") % ip;
    network_machine_container->removeMachine(ip);
}

ZaxeDevice* NetworkMachineManager::findCard(const NetworkMachine* machine) const
{
    if (!machine) {
        return nullptr;
    }
    for (const auto& [ip, dev] : device_map) {
        if (dev && dev->machine().get() == machine) {
            return dev;
        }
    }
    return nullptr;
}

std::shared_ptr<NetworkMachine> NetworkMachineManager::selectedMachine()
{
    if (selected_ip.empty()) {
        return nullptr;
    }
    auto it = device_map.find(selected_ip);
    if (it == device_map.end() || !it->second) {
        return nullptr;
    }
    // After a reconnect the card at this ip shows a newer connection to the same printer.
    std::shared_ptr<NetworkMachine> machine = it->second->machine();
    if (selected_machine.lock() != machine) {
        selected_machine = machine;
        it->second->setSelected(true);
    }
    return machine;
}

std::shared_ptr<NetworkMachine> NetworkMachineManager::findMachine(const NetworkMachine* machine) const
{
    ZaxeDevice* card = findCard(machine);
    return card ? card->machine() : nullptr;
}

void NetworkMachineManager::onMachineMessage(MachineNewMessageEvent& event)
{
    // Only machines shown on a card are of interest; the card keeps such a machine alive, so the
    // pointer is safe to use once found (compared by pointer, never dereferenced before).
    if (!event.nm || !findCard(event.nm)) {
        return;
    }

    auto dev = device_map.find(event.nm->ip);
    if (dev == device_map.end() || dev->second == nullptr) {
        return;
    }

    if (event.event == "states_update") {
        dev->second->updateStates();
    } else if (event.event == "print_progress" || event.event == "temperature_progress" || event.event == "calibration_progress" ||
               event.event == "upload_progress") {
        dev->second->updateStates();
        dev->second->updateProgressValue();
    } else if (event.event == "new_name") {
        dev->second->setName(event.nm->name);
    } else if (event.event == "material_change") {
        dev->second->setMaterialLabel(event.nm->attr->material_label);
    } else if (event.event == "nozzle_change") {
        dev->second->setNozzle(event.nm->attr->nozzle);
    } else if (event.event == "pin_change") {
        dev->second->onPinChanged();
    } else if (event.event == "start_print") {
        dev->second->setFileStart();
    } else if (event.event == "file_init_failed") {
        dev->second->onPrintDenied();
    } else if (event.event == "temperature_update") {
        dev->second->onTemperatureUpdate();
    } else if (event.event == "upload_done") {
        dev->second->onUploadDone();
    } else if (event.event == "layer_change") {
        dev->second->onLayerChanged();
    }
}

void NetworkMachineManager::onMachineAvatarReady(wxCommandEvent& event)
{
    string ip = event.GetString().ToStdString();
    auto   it = device_map.find(ip);
    if (it == device_map.end()) {
        return;
    }
    // BOOST_LOG_TRIVIAL(debug) << boost::format("NetworkMachineManager - Avatar ready on machine: [%1%].") % ip;
    it->second->onAvatarReady();
}

void NetworkMachineManager::applyFilters()
{
    auto searchText = search_ctrl->GetTextCtrl()->GetValue();

    for (auto& [ip, dev] : device_map) {
        if (!dev) {
            continue;
        }

        bool show = true;
        if (filter_state == FilterState::SHOW_AVAILABLE) {
            show = show && !dev->isBusy();
        } else if (filter_state == FilterState::SHOW_BUSY) {
            show = show && dev->isBusy();
        }

        show = show && dev->has(searchText);

        dev->Show(show);
    }

    scrolled_area->Layout();
    scrolled_area->FitInside();
    Layout();
}

bool NetworkMachineManager::prepare_archive(PrintMode mode)
{
    auto& partplate_list    = wxGetApp().plater()->get_partplate_list();
    int   empty_plate_count = 0;
    for (int i = 0; i < partplate_list.get_plate_count(); i++) {
        if (partplate_list.get_plate(i)->empty()) {
            empty_plate_count++;
        }
    }

    int printable_plate_count = partplate_list.get_plate_count() - empty_plate_count;
    if (printable_plate_count == 0) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": Nothing to print!";
        return false;
    }

    if (printable_plate_count == 1) {
        mode = PrintMode::SinglePlate;
    }

    archive.reset();

    if (GUI::wxGetApp().preset_bundle->printers.is_selected_preset_zaxe()) {
        bool is_multi_plate = mode == PrintMode::AllPlates;

        auto get_date_time = []() {
            std::time_t        now = std::time(nullptr);
            std::tm*           lt  = std::localtime(&now);
            std::ostringstream ss;
            ss << std::put_time(lt, "%Y%m%d_%H%M%S");
            return ss.str();
        };

        std::string multi_plate_file_name = (boost::format("xdesktop_%1%") % get_date_time()).str();
        std::string single_plate_file_name{};
        if (!is_multi_plate) {
            for (int i = 0; i < partplate_list.get_plate_count(); i++) {
                auto plate = partplate_list.get_plate(i);
                if (!plate->empty() && plate->is_slice_result_ready_for_export()) {
                    single_plate_file_name = boost::filesystem::path(plate->fff_print()->output_filename("")).stem().string();
                }
            }
        }

        std::string file_name      = (is_multi_plate || single_plate_file_name.empty()) ? multi_plate_file_name : single_plate_file_name;
        std::string sanitized_file_name = sanitize_filename_unicode(file_name);
        std::string file_extension = is_multi_plate ? "zaxemp" : "zaxe";
        boost::filesystem::path _temp_path(wxStandardPaths::Get().GetTempDir().utf8_str().data());
        boost::filesystem::path archive_path(_temp_path);
        archive_path /= (boost::format("%1%.%2%") % sanitized_file_name % file_extension).str();

        archive    = std::make_shared<ZaxeArchive>(archive_path.string(), is_multi_plate);
        auto model = GUI::wxGetApp().preset_bundle->printers.get_selected_preset().name;

        for (int i = 0; i < partplate_list.get_plate_count(); i++) {
            if (mode != PrintMode::AllPlates && partplate_list.get_curr_plate_index() != i) {
                continue;
            }
            auto plate = partplate_list.get_plate(i);
            if (plate->empty()) {
                BOOST_LOG_TRIVIAL(warning) << __func__ << ": Plate " << i << " is empty, skipping...";
                continue;
            }
            auto fff_print = plate->fff_print();

            auto thumnails  = wxGetApp().plater()->get_thumbnails_list_by_plate_index(i);
            auto model_file = wxGetApp().plater()->get_model_path_by_plate_index(i);
            archive->append(thumnails, *fff_print, plate->get_tmp_gcode_path(), model_file);
        }
        bool ret = archive->prepare_file();
        if (!ret) {
            BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " Preparing archive failed";
        }

        return ret;
    }

    return false;
}

bool NetworkMachineManager::print(NetworkMachine* machine, PrintMode mode)
{
    auto create_error_notification = [](const auto& text) {
        auto _plater = wxGetApp().plater();
        _plater->sidebar().show_carousel(true, true);
        _plater->get_notification_manager()->push_notification(NotificationType::CustomNotification,
                                                               NotificationManager::NotificationLevel::WarningNotificationLevel, text);
    };

    // The caller (Plater) keeps a raw pointer to the selected machine, which may have been
    // destroyed since (e.g. the printer reconnected). It is never dereferenced, only used to tell
    // whether a printer was selected. The selection is kept here by ip, as before, and resolved
    // to the card shown for that ip; the local shared_ptr keeps the machine alive for the rest
    // of this function.
    if (!machine || selected_ip.empty()) {
        create_error_notification(_u8L("There is no selected printer, go to zaxe machine carousel and select a printer first"));
        return false;
    }

    std::shared_ptr<NetworkMachine> selected = selectedMachine();
    if (!selected) {
        create_error_notification(_u8L("Selected printer cannot be found in network, please select a printer from Zaxe Machine Carousel"));
        return false;
    }
    machine = selected.get();

    if (machine->isBusy()) {
        if (machine->states->uploading_zaxe_file) {
            create_error_notification(_u8L("Uploading is in progress, please wait"));
            return true;
        } else {
            create_error_notification(_u8L("Selected printer is not available right now"));
            return false;
        }
    }

    auto it = device_map.find(machine->ip);
    // A card at this ip that shows another (newer) connection does not count: select again.
    if (it == device_map.end() || (it->second && it->second->machine() != selected)) {
        create_error_notification(_u8L("Selected printer cannot be found in network, please select a printer from Zaxe Machine Carousel"));
        return false;
    }

    if (!it->second) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " Printer is null";
        return false;
    }

    if (prepare_archive(mode)) {
        enablePrintNowButton(print_enable);
        return it->second->print(archive);
    }

    enablePrintNowButton(print_enable);
    return false;
}

std::shared_ptr<ZaxeArchive> NetworkMachineManager::get_archive(bool support_multiplate, bool force_reset)
{
    bool is_all_plates_selected = wxGetApp().plater()->get_preview_canvas3D()->is_all_plates_selected();
    if (force_reset || !archive || is_all_plates_selected || (archive && (!support_multiplate && archive->support_multiplate()))) {
        auto last_slice_mode = wxGetApp().mainframe->get_last_slice_mode();
        auto mode            = (support_multiplate && (is_all_plates_selected || last_slice_mode == MainFrame::SliceSelectType::eSliceAll)) ?
                                   PrintMode::AllPlates :
                                   PrintMode::SinglePlate;

        if (prepare_archive(mode)) {
            enablePrintNowButton(print_enable);
        }
    }

    return archive;
}

void NetworkMachineManager::setSelected(NetworkMachine* machine)
{
    // Find the card by pointer; the caller's pointer is not dereferenced.
    ZaxeDevice* selected_card = findCard(machine);
    if (selected_card) {
        selected_machine = selected_card->machine();
        selected_ip      = selected_card->machine()->ip;
    } else {
        selected_machine.reset();
        selected_ip.clear();
    }

    for (auto& dev : device_map) {
        if (!dev.second) {
            continue;
        }

        bool is_selected = dev.second == selected_card;
        dev.second->setSelected(is_selected);

        if (is_selected) {
            scrolled_area->GetSizer()->Detach(dev.second);
            scrolled_area->GetSizer()->Prepend(dev.second, 0, wxEXPAND | wxALL, FromDIP(5));
            scrolled_area->Layout();
            scrolled_area->FitInside();
            auto _scrolled_panel = dynamic_cast<wxScrolled<wxPanel>*>(scrolled_area);
            if (_scrolled_panel) {
                _scrolled_panel->Scroll(0, 0);
            }
            Layout();
        }
    }
}
} // namespace Slic3r::GUI
