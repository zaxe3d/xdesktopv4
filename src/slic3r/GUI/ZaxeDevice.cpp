#include "ZaxeDevice.hpp"

#include "libslic3r/Utils.hpp"
#include "libslic3r/ZaxeConfigHelper.hpp"

#include "MsgDialog.hpp"
#include "Plater.hpp"
#include "PartPlate.hpp"
#include "GUI_App.hpp"
#include "NotificationManager.hpp"

#include <set>

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>

#include <wx/filename.h>
#include <wx/stdpaths.h>

namespace Slic3r::GUI {
const wxString gray100{"#F2F4F7"};
const wxString gray200{"#EAECF0"};
const wxString gray300{"#D0D5DD"};
const wxString gray400{"#98A2B3"};
const wxString gray500{"#667085"};
const wxString gray700{"#344054"};
const wxString blue500{"#009ADE"};

const wxString progress_calib_color{"#FFA500"};
const wxString progress_danger_color{"#F25A46"};
const wxString progress_success_color{"#009BDF"};
const wxString progress_uploading_color{"#00FF00"};

ZaxeDevice::ZaxeDevice(std::shared_ptr<NetworkMachine> _nm, wxWindow* parent, wxPoint pos, wxSize size)
    : wxPanel(parent, wxID_ANY, pos, size), nm_owner(_nm), nm(_nm.get()), timer(new wxTimer()), highlight_timer(new wxTimer()), capabilities(_nm.get())
{
    SetBackgroundColour(*wxWHITE);
    wxGetApp().UpdateDarkUI(this);

    auto header_sizer = createHeader();
    createAvatar();
    auto state_info_sizer = createStateInfo();
    auto print_btn_sizer  = createPrintButton();
    createProgressLine();
    auto icon_btns_sizer    = createIconButtons();
    auto version_info_sizer = createVersionInfoSizer();
    detailed_info_sizer     = createDetailedInfo();
    auto seperator          = createSeperator();

    auto s1 = new wxBoxSizer(wxHORIZONTAL);
    s1->Add(progress_line, 19, wxALIGN_CENTER | wxALL, FromDIP(3));
    s1->Add(print_btn_sizer, 0, wxALIGN_CENTER | wxALL, FromDIP(1));
    s1->AddStretchSpacer(1);
    s1->Add(icon_btns_sizer, 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(1));

    auto s2 = new wxBoxSizer(wxVERTICAL);
    s2->Add(state_info_sizer, 0, wxEXPAND | wxALL, FromDIP(1));
    s2->Add(s1, 0, wxEXPAND | wxALL, FromDIP(1));

    auto body_sizer = new wxBoxSizer(wxHORIZONTAL);
    body_sizer->Add(avatar_rect, 0, wxALL, FromDIP(1));
    body_sizer->Add(s2, 1, wxALIGN_CENTER | wxALL, FromDIP(1));

    auto sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(header_sizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(3));
    sizer->Add(body_sizer, 1, wxEXPAND | wxALL, FromDIP(3));
    sizer->Add(version_info_sizer, 0, wxALIGN_RIGHT, FromDIP(3));
    sizer->Add(detailed_info_sizer, 0, wxALIGN_CENTER | wxALL, FromDIP(10));
    sizer->Add(seperator, 0, wxEXPAND | wxTOP, FromDIP(5));

    SetSizer(sizer);

    updateStates();
    Layout();

    timer->Bind(wxEVT_TIMER, [&](wxTimerEvent& evt) { onTimer(evt); });
    highlight_timer->Bind(wxEVT_TIMER, [&, i = 0](wxTimerEvent& evt) mutable {
        wxString icon = "zaxe_magic_star_100";
        if (i == 1) {
            icon = "zaxe_magic_star_300";
        } else if (i == 2) {
            icon = "zaxe_magic_star_500";
        } else {
            i = 0;
        }

        highlight_icon->SetIcon(icon);
        Refresh();
        i++;
    });
}

ZaxeDevice::~ZaxeDevice()
{
    if (timer->IsRunning()) {
        timer->Stop();
    }

    if (highlight_timer->IsRunning()) {
        highlight_timer->Stop();
    }
}

void ZaxeDevice::onTimer(wxTimerEvent& event)
{
    printing_time_val->SetLabel(get_time_hms(wxDateTime::Now().GetTicks() - nm->attr->start_time) + " / " + nm->attr->estimated_time);
}

wxSizer* ZaxeDevice::createHeader()
{
    string model_str = boost::to_upper_copy(nm->attr->device_model);
    boost::replace_all(model_str, "PLUS", "+");

    model_btn = new Button(this, wxString(model_str.c_str(), wxConvUTF8), "", wxBORDER_NONE, FromDIP(24));
    model_btn->SetPaddingSize(wxSize(4, 3));
    model_btn->SetTextColor(*wxWHITE);
    model_btn->SetBackgroundColor(gray500);
    wxGetApp().UpdateDarkUI(model_btn);
    model_btn->Show(!is_expanded);

    model_btn_expanded = new Button(this, wxString(model_str.c_str(), wxConvUTF8), "", wxBORDER_NONE, FromDIP(24));
    model_btn_expanded->SetPaddingSize(wxSize(4, 3));
    model_btn_expanded->SetTextColor(*wxWHITE);
    model_btn_expanded->SetBackgroundColor(blue500);
    wxGetApp().UpdateDarkUI(model_btn_expanded);
    model_btn_expanded->Show(is_expanded);

    device_name = new Label(this, wxString(nm->name.c_str(), wxConvUTF8), wxALIGN_CENTER_VERTICAL);
    device_name->SetFont(::Label::Body_16);
    device_name->SetForegroundColour(gray400);
    wxGetApp().UpdateDarkUI(device_name);

    device_name_ctrl = new wxTextCtrl(this, wxID_ANY, wxString(nm->name.c_str(), wxConvUTF8), wxDefaultPosition, wxDefaultSize,
                                      wxTE_LEFT | wxSIMPLE_BORDER | wxTE_PROCESS_ENTER);
    device_name_ctrl->SetMaxLength(15);
    device_name_ctrl->Hide();
    wxGetApp().UpdateDarkUI(device_name_ctrl);
    device_name_ctrl_visible = false;

    highlight_icon = new Button(this, "", "zaxe_magic_star_100", wxBORDER_NONE, FromDIP(24));
    highlight_icon->SetPaddingSize(wxSize(3, 3));
    highlight_icon->SetToolTip(_L("Selected printer"));
    wxGetApp().UpdateDarkUI(highlight_icon);
    highlight_icon->Hide();

    lock_icon = new Button(this, "", "zaxe_lock", wxBORDER_NONE, FromDIP(24));
    lock_icon->SetPaddingSize(wxSize(3, 3));
    lock_icon->SetToolTip(_L("Pin Code Activated"));
    wxGetApp().UpdateDarkUI(lock_icon);
    lock_icon->Show(nm->attr->has_pin);

    expand_btn = new Button(this, "", "zaxe_arrow_down", wxBORDER_NONE, FromDIP(24));
    expand_btn->SetPaddingSize(wxSize(3, 3));
    wxGetApp().UpdateDarkUI(expand_btn);
    is_expanded = false;

    auto sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(model_btn, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(1));
    sizer->Add(model_btn_expanded, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(1));
    sizer->Add(device_name, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(1));
    sizer->Add(device_name_ctrl, 10, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(1));
    sizer->AddStretchSpacer(1);
    sizer->Add(highlight_icon, 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(3));
    sizer->Add(lock_icon, 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(3));
    sizer->Add(expand_btn, 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(3));

    device_name->Bind(wxEVT_LEFT_DOWN, [&](auto& evt) {
        toggleDeviceNameWidgets();
        device_name_ctrl->SetFocus();
        device_name_ctrl->SetInsertionPointEnd();
    });

    device_name_ctrl->Bind(wxEVT_CHAR_HOOK, [&](auto& evt) {
        if (evt.GetKeyCode() == WXK_ESCAPE) {
            setName(nm->name);
            toggleDeviceNameWidgets();
        }
        evt.Skip();
    });

    device_name_ctrl->Bind(wxEVT_TEXT_ENTER, [&](auto& evt) {
        applyDeviceName();
        toggleDeviceNameWidgets();
        evt.Skip();
    });

    device_name_ctrl->Bind(wxEVT_KILL_FOCUS, [&](auto& evt) {
        applyDeviceName();
        toggleDeviceNameWidgets();
        evt.Skip();
    });

    expand_btn->Bind(wxEVT_BUTTON, [&](auto& e) {
        is_expanded = !is_expanded;
        expand_btn->SetIcon(is_expanded ? "zaxe_arrow_up_active" : "zaxe_arrow_down");
        model_btn->Show(!is_expanded);
        model_btn_expanded->Show(is_expanded);
        device_name->SetForegroundColour(is_expanded ? blue500 : gray400);
        detailed_info_sizer->Show(is_expanded);
        updatePrintInfo();
        Layout();
        GetParent()->Layout();
        GetParent()->FitInside();
    });

    highlight_icon->Bind(wxEVT_BUTTON, [&](auto& e) {
        wxGetApp().plater()->get_notification_manager()->push_notification(NotificationType::CustomNotification,
                                                                           NotificationManager::NotificationLevel::PrintInfoNotificationLevel,
                                                                           _L("Printer with blinking star is selected.").ToUTF8().data());
    });

    return sizer;
}

void ZaxeDevice::createAvatar()
{
    avatar_rect = new RoundedRectangle(this, gray200, wxDefaultPosition, wxSize(FromDIP(75), FromDIP(75)), FromDIP(8), 1);
    wxGetApp().UpdateDarkUI(avatar_rect);
    default_avatar = create_scaled_bitmap(get_cover_file_name(), avatar_rect, 48);
    avatar         = new wxStaticBitmap(avatar_rect, wxID_ANY, default_avatar, wxDefaultPosition, wxDefaultSize);

    auto avatar_sizer = new wxBoxSizer(wxVERTICAL);
    avatar_sizer->Add(avatar, 1, wxEXPAND | wxALIGN_CENTER, 0);

    avatar_rect->SetSizer(avatar_sizer);
    avatar_rect->Layout();

    if (capabilities.hasCam()) {
        avatar->Bind(wxEVT_LEFT_DCLICK, [&](auto& e) {
            switch_cam_on();
            e.Skip();
        });
    }
}

wxSizer* ZaxeDevice::createStateInfo()
{
    status_title = new Label(this, "");
    status_title->SetFont(::Label::Head_12);
    status_title->SetForegroundColour(gray700);
    wxGetApp().UpdateDarkUI(status_title);
    status_title->Hide();

    status_desc = new Label(this, "");
    status_desc->SetFont(::Label::Body_12);
    status_desc->SetForegroundColour(gray700);
    wxGetApp().UpdateDarkUI(status_desc);
    status_desc->Hide();

    status_desc_icon = new Button(this, "", "zaxe_red_warning", wxBORDER_NONE, FromDIP(24));
    status_desc_icon->SetPaddingSize(wxSize(0, 0));
    wxGetApp().UpdateDarkUI(status_desc_icon);
    status_desc_icon->Hide();

    auto desc_sizer = new wxBoxSizer(wxHORIZONTAL);
    desc_sizer->Add(status_desc_icon, 0, wxALIGN_CENTER);
    desc_sizer->Add(status_desc, 0, wxALIGN_CENTER);

    auto sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(status_title, 0, wxEXPAND | wxALL, FromDIP(1));
    sizer->Add(desc_sizer, 0, wxEXPAND | wxALL, FromDIP(1));

    status_desc_icon->Bind(wxEVT_BUTTON, [this](auto&) {
        if (nm->states->bedOccupied || nm->states->bedDirty) {
            if (capabilities.can_set_bed_state()) {
                confirm([&] { nm->set_bed_ready(); },
                        _L("The print bed might not be ready for the next print. Please ensure it is clean and press YES to continue."));
            } else {
                confirm([] {}, _L("The print bed might not be ready for the next print. Please ensure it is clean and press OK on the "
                                  "printer screen to continue."));
            }
        } else if (nm->states->has_update && capabilities.hasRemoteUpdate()) {
            confirm([&] { nm->fw_update(); }, _L("Do you want to update your printer?"));
        }
    });

    return sizer;
}

wxSizer* ZaxeDevice::createPrintButton()
{
    print_btn_mode = PrintBtnMode::Prepare;
    print_btn      = new Button(this, _L("Prepare"));
    print_btn->SetPaddingSize(wxSize(8, 5));
    print_btn->SetBackgroundColor(*wxWHITE);
    auto color = StateColor(std::pair<wxColour, int>(gray300, StateColor::Disabled), std::pair<wxColour, int>(blue500, StateColor::Normal));
    print_btn->SetBorderColor(color);
    print_btn->SetTextColor(color);
    wxGetApp().UpdateDarkUI(print_btn);

    auto sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(print_btn, 0, wxALIGN_CENTER | wxALL, FromDIP(1));

    print_btn->Bind(wxEVT_BUTTON, [this](auto& evt) {
        BOOST_LOG_TRIVIAL(info) << "Print button pressed on " << nm->name;
        print_btn->Enable(false);

        if (print_btn_mode == PrintBtnMode::Prepare) {
            evt.SetClientData(nm);
            wxPostEvent(GetParent(), evt);
        } else {
            auto net_manager = dynamic_cast<NetworkMachineManager*>(GetParent()->GetParent());
            if (net_manager) {
                auto archive = net_manager->get_archive(capabilities.canPrintMultiPlate(), true);
                if (archive) {
                    print(archive);
                }
            }
        }

        print_btn->Enable(true);
    });

    return sizer;
}

void ZaxeDevice::createProgressLine()
{
    progress_line = new wxPanel(this);
    progress_line->SetBackgroundColour(*wxWHITE);
    wxGetApp().UpdateDarkUI(progress_line);

    progress_bar = new ProgressBar(progress_line);
    progress_bar->ShowNumber(false);
    progress_bar->SetProgressForedColour(gray200);
    progress_bar->SetProgressBackgroundColour(blue500);
    wxGetApp().UpdateDarkUI(progress_bar);

    progress_label = new Label(progress_line, "", wxALIGN_CENTER_VERTICAL);
    progress_label->SetFont(Label::Head_14);
    wxGetApp().UpdateDarkUI(progress_label);

    auto sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(progress_bar, 1, wxALIGN_CENTER | wxALL, FromDIP(1));
    sizer->Add(progress_label, 0, wxALIGN_CENTER | wxALL, FromDIP(1));

    progress_line->SetSizer(sizer);
    progress_line->Layout();
}

wxSizer* ZaxeDevice::createIconButtons()
{
    auto create_icon_btn = [&](const auto& icon_name, const wxString& tool_tip, auto callback) {
        auto       btn = new Button(this, "", icon_name, wxBORDER_NONE, FromDIP(24));
        StateColor btn_bg(std::pair<wxColour, int>(gray300, StateColor::Pressed), std::pair<wxColour, int>(gray200, StateColor::Hovered),
                          std::pair<wxColour, int>(gray100, StateColor::Normal));
        btn->SetBackgroundColor(btn_bg);
        btn->SetPaddingSize(wxSize(2, 2));
        btn->SetToolTip(tool_tip);
        wxGetApp().UpdateDarkUI(btn);
        btn->Bind(wxEVT_BUTTON, callback);
        return btn;
    };

    pause_btn   = create_icon_btn("zaxe_pause", _L("Pause"), [&](const auto&) { pauseViaPin(); });
    resume_btn  = create_icon_btn("zaxe_resume", _L("Resume"), [&](const auto&) { resumeViaPin(); });
    stop_btn    = create_icon_btn("zaxe_stop", _L("Stop"), [&](const auto&) {
        // While a file is being sent the same button cancels the upload instead of a print.
        if (isUploadingOnly()) {
            if (canCancelUpload())
                cancelUpload();
        } else {
            cancelViaPin();
        }
    });
    preheat_btn = create_icon_btn("zaxe_preheat", _L("Preheat"), [&](const auto&) { togglePreheatViaPin(); });
    say_hi_btn  = create_icon_btn("zaxe_hello", _L("Say Hi!"), [&](const auto&) { nm->sayHi(); });
    unload_btn  = create_icon_btn("zaxe_unload", _L("Unload filament"), [&](const auto&) { unloadFilamentViaPin(); });

    toggle_leds_btn = create_icon_btn(nm->states->ledsSwitchedOn ? "zaxe_lights_on" : "zaxe_lights_off", _L("Toggle Leds"),
                                      [&](const auto& evt) {
                                          if (nm->states->ledsSwitchedOn) {
                                              confirm([&] { nm->toggleLeds(); },
                                                      _L("Turning off the LEDs will disable error detection (if it is on), are you sure?"));
                                          } else {
                                              nm->toggleLeds();
                                          }
                                      });
    toggle_leds_btn->Show(capabilities.canToggleLeds());

    camera_btn = create_icon_btn("zaxe_cam", _L("Camera"), [&](auto& e) {
        switch_cam_on();
        e.Skip();
    });
    camera_btn->Show(capabilities.hasCam());

    auto sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(pause_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(resume_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(stop_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(preheat_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(say_hi_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(unload_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(toggle_leds_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Add(camera_btn, 1, wxRIGHT, FromDIP(5));
    sizer->Layout();
    return sizer;
}

wxSizer* ZaxeDevice::createVersionInfoSizer()
{
    version = new Label(this, nm->attr->firmware_version.GetVersionString(), wxALIGN_RIGHT);
    version->SetForegroundColour(gray500);
    version->SetFont(::Label::Body_10);
    wxGetApp().UpdateDarkUI(version);

    auto sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(version);
    return sizer;
}

wxSizer* ZaxeDevice::createDetailedInfo()
{
    auto create_label = [&](const auto& font, const wxString& txt) {
        auto l = new Label(this, txt, wxALIGN_LEFT);
        l->SetFont(font);
        wxGetApp().UpdateDarkUI(l);
        return l;
    };

    wxFont bold_font   = ::Label::Head_12;
    wxFont normal_font = ::Label::Body_12;

    printing_file     = create_label(bold_font, _L("File"));
    printing_file_val = create_label(normal_font, wxString(nm->attr->printing_file.c_str(), wxConvUTF8));
    printing_file_val->Wrap(FromDIP(200));

    printing_time     = create_label(bold_font, _L("Elapsed / Estimated time"));
    printing_time_val = create_label(normal_font, "");

    auto material = create_label(bold_font, _L("Material"));
    material_val  = create_label(normal_font, "");

    auto nozzle = create_label(bold_font, _L("Nozzle"));
    nozzle_val  = create_label(normal_font, nm->attr->is_lite ? "-" : nm->attr->nozzle + "mm");

    auto nozzle_temp = create_label(bold_font, _L("Nozzle Temp."));
    nozzle_temp_val  = create_label(normal_font, "");

    auto plate_temp = create_label(bold_font, _L("Plate Temp."));
    plate_temp_val  = create_label(normal_font, "");

    auto ip_addr     = create_label(bold_font, _L("IP Address"));
    auto ip_addr_val = create_label(normal_font, nm->ip);

    auto remaining_filament = create_label(bold_font, _L("Remaining Filament"));
    remaining_filament_val  = create_label(normal_font, get_remaining_filament());

    auto sizer = new wxFlexGridSizer(7, 2, FromDIP(5), FromDIP(15));
    sizer->Add(printing_file, 0, wxEXPAND);
    sizer->Add(printing_file_val, 0, wxEXPAND);
    sizer->Add(printing_time, 0, wxEXPAND);
    sizer->Add(printing_time_val, 0, wxEXPAND);
    sizer->Add(material, 0, wxEXPAND);
    sizer->Add(material_val, 0, wxEXPAND);
    sizer->Add(nozzle, 0, wxEXPAND);
    sizer->Add(nozzle_val, 0, wxEXPAND);
    sizer->Add(nozzle_temp, 0, wxEXPAND);
    sizer->Add(nozzle_temp_val, 0, wxEXPAND);
    sizer->Add(plate_temp, 0, wxEXPAND);
    sizer->Add(plate_temp_val, 0, wxEXPAND);
    sizer->Add(ip_addr, 0, wxEXPAND);
    sizer->Add(ip_addr_val, 0, wxEXPAND);
    sizer->Add(remaining_filament, 0, wxEXPAND);
    sizer->Add(remaining_filament_val, 0, wxEXPAND);

    sizer->Show(false);

    return sizer;
}

wxPanel* ZaxeDevice::createSeperator()
{
    auto seperator = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(-1, FromDIP(1)));
    seperator->SetBackgroundColour(gray200);
    wxGetApp().UpdateDarkUI(seperator);
    return seperator;
}

void ZaxeDevice::updateStates()
{
    updateProgressLine();
    updateTimer();
    updatePrintButton();
    updateStatusText();
    updateAvatar();
    updateIconButtons();
    setFilamentPresent(nm->states->filamentPresent);
    updatePrintInfo();

    Layout();
    Refresh();
}

void ZaxeDevice::updateProgressLine()
{
    bool show = nm->isBusy() && !nm->states->hasError && !nm->states->updatingFw && !nm->states->calibrating;
    progress_line->Show(show);
    updateProgressValue();

    if (nm->states->is_calibrating()) {
        progress_bar->SetProgressBackgroundColour(progress_calib_color);
    } else if (nm->states->uploading_zaxe_file) {
        progress_bar->SetProgressBackgroundColour(progress_uploading_color);
    } else if (nm->states->heating) {
        progress_bar->SetProgressBackgroundColour(progress_danger_color);
    } else {
        progress_bar->SetProgressBackgroundColour(blue500);
    }
    wxGetApp().UpdateDarkUI(progress_bar);
}

void ZaxeDevice::updateTimer()
{
    if (!nm->states->bedOccupied && !nm->states->bedDirty && !nm->states->heating && !nm->states->paused && !nm->states->hasError &&
        nm->states->printing) {
        if (!timer->IsRunning()) {
            timer->Start(1000);
        }
    }
    if ((nm->states->hasError || nm->states->paused || !nm->states->printing) && timer->IsRunning()) {
        timer->Stop();
    }
}

void ZaxeDevice::updateProgressValue()
{
    int _progress = 0;
    if (nm->states->uploading_zaxe_file) {
        _progress = nm->upload_progress_info->progress;
    } else {
        _progress = nm->progress;
    }
    progress_bar->SetProgress(_progress);
    progress_label->SetLabel(wxString::Format("%d%%", _progress));

    Layout();
    Refresh();
}

void ZaxeDevice::updatePrintButton()
{
    is_print_btn_visible = !nm->isBusy() && !nm->states->bedOccupied && !nm->states->bedDirty && !nm->states->hasError;
    print_btn->Show(is_print_btn_visible);
}

void ZaxeDevice::updateStatusText()
{
    wxString title      = "";
    wxString desc       = "";
    wxString desc_color = gray700;
    wxString desc_icon  = "";

    if (nm->states->updatingFw) {
        title = _L("Updating");
    } else if (nm->states->bedOccupied) {
        title = _L("Bed is occupied");
    } else if (nm->states->bedDirty) {
        title = _L("Bed might be occupied");
    } else if (nm->states->is_calibrating()) {
        title = _L("Calibrating");
    } else if (nm->states->heating) {
        title = _L("Heating");
    } else if (nm->states->paused) {
        title = _L("Paused");
    } else if (nm->states->printing) {
        title = _L("Printing");
    } else if (nm->states->uploading_zaxe_file) {
        title = _L("Uploading");
    } else if (!nm->isBusy()) {
        title = _L("Ready to use");
    }

    if (nm->states->hasError) {
        desc       = _L("Device is in error state!");
        desc_color = "#E22005";
        desc_icon  = "zaxe_red_warning";
    } else if (!nm->isBusy() && (nm->states->bedOccupied || nm->states->bedDirty)) {
        desc       = _L("Please take your print!");
        desc_color = progress_success_color;
        desc_icon  = "zaxe_box_tick";
    } else if (nm->states->is_calibrating() || nm->states->heating) {
    } else if (nm->states->printing) {
        desc = _L("Processing");
        if (nm->attr->total_layers >= 0 && nm->attr->current_layer >= 0) {
            desc = wxString::Format("%s... %d/%d", desc, nm->attr->current_layer, nm->attr->total_layers);
        }
    } else if (nm->states->has_update && capabilities.hasRemoteUpdate() && !nm->isBusy()) {
        desc       = _L("Update available");
        desc_color = "#F4B617";
        desc_icon  = "zaxe_warning_1";
    } else if (nm->states->uploading_zaxe_file) {
        if (nm->upload_progress_info->transferred_size.empty() || nm->upload_progress_info->total_size.empty()) {
            desc = _L("Please wait...");
        } else {
            desc = wxString::Format("%s / %s (%s)", nm->upload_progress_info->transferred_size, nm->upload_progress_info->total_size,
                                    nm->upload_progress_info->transfer_speed);
        }
    } else if (nm->states->updatingFw) {
        desc       = _L("In progress");
        desc_color = blue500;
    }

    status_title->SetLabel(title);
    status_title->Show(!title.empty());

    if (!desc_icon.empty()) {
        status_desc_icon->SetIcon(desc_icon);
    }
    status_desc_icon->Show(!desc_icon.empty());

    status_desc->SetLabel(desc);
    status_desc->SetForegroundColour(desc_color);
    wxGetApp().UpdateDarkUI(status_desc);
    status_desc->Show(!desc.empty());
}

void ZaxeDevice::updateAvatar()
{
    if (capabilities.hasSnapshot()) {
        if (nm->states->heating || nm->states->printing || nm->states->calibrating || nm->states->bedOccupied) {
            // nm->downloadAvatar();
        } else {
            avatar->SetBitmap(default_avatar);
            avatar_rect->Layout();
            avatar_rect->Refresh();
        }
    }
}

void ZaxeDevice::updateIconButtons()
{
    pause_btn->Show(!nm->states->updatingFw && nm->states->printing && !nm->states->paused && !nm->states->heating);
    resume_btn->Show(!nm->states->updatingFw && nm->states->printing && nm->states->paused && !nm->states->heating);
    // Also shown during an upload that can be cancelled safely, where it cancels the upload (see createIconButtons()).
    stop_btn->Show(!nm->states->updatingFw && nm->isBusy() && (nm->states->printing || !nm->states->uploading_zaxe_file || canCancelUpload()));
    stop_btn->SetToolTip(isUploadingOnly() ? _L("Cancel upload") : _L("Stop"));

    preheat_btn->Show(!nm->isBusy() && !nm->states->bedOccupied && !nm->states->bedDirty && !nm->states->hasError);
    preheat_btn->SetIcon(nm->states->preheat ? "zaxe_preheat_active" : "zaxe_preheat");

    say_hi_btn->Show(!nm->isBusy() && !nm->states->bedOccupied && !nm->states->bedDirty && !nm->states->hasError);

    unload_btn->Show(capabilities.canUnloadFilament() && !nm->isBusy() && !nm->states->bedOccupied && !nm->states->bedDirty &&
                     !nm->states->hasError);

    toggle_leds_btn->SetIcon(nm->states->ledsSwitchedOn ? "zaxe_lights_on" : "zaxe_lights_off");
    toggle_leds_btn->Show(!nm->states->updatingFw && capabilities.canToggleLeds());
}

void ZaxeDevice::updatePrintInfo()
{
    printing_file->Show(is_expanded && nm->states->printing);
    printing_file_val->Show(is_expanded && nm->states->printing);

    printing_time->Show(is_expanded && nm->states->printing && !nm->states->is_calibrating());
    printing_time_val->Show(is_expanded && nm->states->printing && !nm->states->is_calibrating());
}

void ZaxeDevice::onTemperatureUpdate()
{
    nozzle_temp_val->SetLabel(wxString::Format("%.1f %sC", nm->attr->nozzle_temp, wxString::FromUTF8("\xC2\xB0")));
    plate_temp_val->SetLabel(wxString::Format("%.1f %sC", nm->attr->bed_temp, wxString::FromUTF8("\xC2\xB0")));

    Refresh();
}

void ZaxeDevice::onAvatarReady()
{
    if (nm) {
        if (nm->states->heating || nm->states->printing || nm->states->calibrating || nm->states->bedOccupied) {
            auto scaled_avatar = nm->getAvatar().ConvertToImage().Scale(FromDIP(60), FromDIP(60), wxIMAGE_QUALITY_HIGH);
            avatar->SetBitmap(scaled_avatar);
            avatar_rect->Layout();
            avatar_rect->Refresh();
        }
    }
}

void ZaxeDevice::onPrintButtonStateChanged(bool print_enable, std::shared_ptr<ZaxeArchive> archive)
{
    if (!print_enable) {
        print_btn_mode = PrintBtnMode::Prepare;
    } else {
        std::vector<string> sPV;
        split(sPV, GUI::wxGetApp().preset_bundle->printers.get_selected_preset().name, is_any_of("-"));
        string pN = sPV[0]; // ie: Zaxe Z3S - 0.6 nozzle -> Zaxe Z3S
        string dM = boost::to_upper_copy(nm->attr->device_model);
        boost::replace_all(dM, "PLUS", "+");
        auto s = pN.find(dM);
        trim(pN);

        std::string sliced_info_model{};
        std::string sliced_info_nozzle{};
        std::string sliced_info_material{};
        if (archive) {
            sliced_info_model    = archive->get_info("model");
            sliced_info_nozzle   = archive->get_info("nozzle_diameter");
            sliced_info_material = archive->get_info("material");
        } else {
            auto& cfg            = wxGetApp().plater()->get_partplate_list().get_curr_plate()->fff_print()->full_print_config();
            sliced_info_model    = ZaxeConfigHelper::get_printer_model(cfg).first;
            sliced_info_nozzle   = ZaxeConfigHelper::get_nozzle(cfg);
            sliced_info_material = ZaxeConfigHelper::get_material(cfg);
        }

        std::string model_nozzle_attr = dM + " " + nm->attr->nozzle;
        std::string model_nozzle_arch = sliced_info_model + " " + sliced_info_nozzle;

        if ((s == std::string::npos || pN.length() != dM.length() + s) ||
            (!nm->attr->is_lite && nm->states->filamentPresent && nm->attr->material != "custom" &&
             nm->attr->material.compare(sliced_info_material) != 0) ||
            (!nm->attr->is_lite && !case_insensitive_compare(model_nozzle_attr, model_nozzle_arch))) {
            print_btn_mode = PrintBtnMode::Prepare;
        } else {
            print_btn_mode = PrintBtnMode::Print;
        }
    }

    print_btn->SetLabel(print_btn_mode == PrintBtnMode::Prepare ? _L("Prepare") : _L("Print now"));
    Layout();
    Refresh();
}

void ZaxeDevice::onPrintDenied()
{
    // Todo: uploading is already false, dialog is never constructed
    if (nm->states->uploading_zaxe_file) {
        RichMessageDialog dialog(GetParent(), _L("Failed to start printing"), _L("XDesktop: Unknown error"), wxICON_ERROR);
        dialog.ShowModal();

        nm->states->uploading_zaxe_file = false;
        updateStates();
    }
}

bool ZaxeDevice::isBusy() { return nm->isBusy(); }

void ZaxeDevice::setName(const string& name)
{
    device_name->SetLabel(wxString(name.c_str(), wxConvUTF8));
    device_name_ctrl->SetValue(wxString(name.c_str(), wxConvUTF8));
}

wxString ZaxeDevice::getName() const { return device_name->GetLabel(); }

void ZaxeDevice::applyDeviceName()
{
    auto val = device_name_ctrl->GetValue().Strip(wxString::both);
    if (val.empty()) {
        setName(nm->name);
    } else if (nm->name != val.ToStdString()) {
        nm->changeName(val.char_str());
    }
}

void ZaxeDevice::toggleDeviceNameWidgets()
{
    if (device_name_ctrl_visible) {
        device_name_ctrl->Hide();
        device_name->Show();
    } else {
        device_name->Hide();
        device_name_ctrl->Show();
    }

    device_name_ctrl_visible = !device_name_ctrl_visible;

    Layout();
    Refresh();
}

void ZaxeDevice::confirm(function<void()> cb, const wxString& question)
{
    RichMessageDialog dialog(GetParent(), question, _L("XDesktop: Confirmation"), wxICON_QUESTION | wxYES_NO);
    dialog.SetYesNoLabels(_L("Yes"), _L("No"));
    int res = dialog.ShowModal();
    if (res == wxID_YES)
        cb();
}

void ZaxeDevice::setMaterialLabel(const std::string& material_label)
{
    if (nm->attr->firmware_version.GetMajor() >= 3 && nm->attr->firmware_version.GetMinor() >= 5 && !nm->states->filamentPresent) {
        material_val->SetLabel(_L("Not installed"));
    } else {
        material_val->SetLabel(wxString(material_label.c_str(), wxConvUTF8));
    }
    remaining_filament_val->SetLabel(get_remaining_filament());
    Refresh();
}

void ZaxeDevice::setFilamentPresent(bool present) { setMaterialLabel(nm->attr->material_label); }

void ZaxeDevice::setNozzle(const std::string& nozzle)
{
    nozzle_val->SetLabel(nm->attr->nozzle + "mm");
    Refresh();
}

void ZaxeDevice::setFileStart()
{
    printing_file_val->SetLabel(wxString(nm->attr->printing_file.c_str(), wxConvUTF8));
    Refresh();
    Layout();
}

bool ZaxeDevice::has(const wxString& search_text)
{
    auto txt = search_text.Lower();

    return getName().Lower().Find(txt) != wxNOT_FOUND || wxString(nm->ip).Find(txt) != wxNOT_FOUND ||
           material_val->GetLabel().Lower().Find(txt) != wxNOT_FOUND || nozzle_val->GetLabel().Lower().Find(txt) != wxNOT_FOUND ||
           model_btn->GetLabel().Lower().Find(txt) != wxNOT_FOUND || version->GetLabelText().Lower().Find(txt) != wxNOT_FOUND;
}

bool ZaxeDevice::print(std::shared_ptr<ZaxeArchive> archive)
{
    BOOST_LOG_TRIVIAL(info) << __func__ << ": " << __LINE__;

    if (!archive) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " Archive not ready!";
        return false;
    }

    if (!is_print_btn_visible) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " Print button should not be visible!";
        return false;
    }

    if (archive->support_multiplate() && !capabilities.canPrintMultiPlate()) {
        wxMessageBox(_L("To support multi plate print, update your printer"), _L("Feature not supported"), wxICON_ERROR);
        return false;
    }

    std::vector<string> sPV;
    split(sPV, GUI::wxGetApp().preset_bundle->printers.get_selected_preset().name, is_any_of("-"));
    string pN = sPV[0]; // ie: Zaxe Z3S - 0.6 nozzle -> Zaxe Z3S
    string dM = boost::to_upper_copy(nm->attr->device_model);
    boost::replace_all(dM, "PLUS", "+");
    auto s = pN.find(dM);
    trim(pN);

    std::string model_nozzle_attr = dM + " " + nm->attr->nozzle;
    std::string model_nozzle_arch = archive->get_info("model") + " " + archive->get_info("nozzle_diameter");

    if (is_there(nm->attr->device_model, {"x3"}) && !nm->states->usbPresent) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " USB stick is mandatory to print with this device!";
        wxMessageBox(_L("Please insert a usb stick before start printing."), _L("USB stick not found"), wxICON_ERROR);
        return false;
    }

    if (s == std::string::npos || pN.length() != dM.length() + s) {
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " Device model does NOT match!";
        BOOST_LOG_TRIVIAL(error) << __func__ << ": " << __LINE__ << " pN: " << pN << " dM: " << dM;
        wxMessageBox(_L("Device model does NOT match. Please reslice with "
                        "the correct model."),
                     _L("Wrong device model"), wxOK | wxICON_ERROR);
        return false;
    }

    if(capabilities.is_old_x4()) {
        wxMessageBox(_L("Please update your printer."),
                     _L("Incompatible device"), wxICON_ERROR);
        return false;
    }

    if (!nm->attr->is_lite && nm->states->filamentPresent && nm->attr->material != "custom" &&
        nm->attr->material.compare(archive->get_info("material")) != 0) {
        BOOST_LOG_TRIVIAL(warning) << "Wrong material type, filamentPresent: " << nm->states->filamentPresent
                                   << " deviceMaterial: " << nm->attr->material << " slicerMaterial: " << archive->get_info("material");
        wxMessageBox(_L("Materials don't match with this device. Please "
                        "reslice with the correct material."),
                     _L("Wrong material type"), wxICON_ERROR);
        return false;
    }

    if (!nm->states->filamentPresent && nm->attr->firmware_version.GetMajor() >= 3 && nm->attr->firmware_version.GetMinor() >= 5) {
        bool confirmed = false;
        confirm([&] { confirmed = true; }, _L("No filament sensed. Do you really want to continue "
                                              "printing?"));
        if (!confirmed)
            return false;
    }

    if (!nm->attr->is_lite && !case_insensitive_compare(model_nozzle_attr, model_nozzle_arch)) {
        BOOST_LOG_TRIVIAL(warning) << "Wrong nozzle type, deviceNozzle: " << model_nozzle_attr << " slicerNozzle: " << model_nozzle_arch;
        wxMessageBox(_L("Currently installed nozzle on device doesn't match with this "
                        "slice. Please reslice with the correct nozzle."),
                     _L("Wrong nozzle type"), wxICON_ERROR);
        return false;
    }

    std::optional<std::string> pin = std::nullopt;
    if (capabilities.has_upload_pin_protection() && nm->attr->has_pin) {
        pin = getPin();
        if(!pin.has_value()) {
            BOOST_LOG_TRIVIAL(warning) << "Pin code is not privided, cancel print";
            return false;
        }
    }

    // The thread owns a reference to the machine and does not touch this card, which may be
    // deleted (printer disconnected) while the upload is still running.
    std::thread t([machine = nm_owner, archive_path = archive->get_path(), _pin = pin]() {
        if (machine->attr->is_lite) {
            machine->upload(wxGetApp().plater()->get_gcode_path().c_str(), _pin.value_or("zaxe"),
                            translate_chars(wxGetApp().plater()->get_filename().ToStdString()).c_str());
        } else {
            BOOST_LOG_TRIVIAL(info) << "Print started for " << machine->name;
            machine->upload(archive_path.c_str(), _pin.value_or("zaxe"));
        }
    });
    t.detach(); // crusial. otherwise blocks main thread.
    return true;
}

void ZaxeDevice::onUploadDone()
{
    updateStates();
    wxGetApp().plater()->get_notification_manager()->push_notification(NotificationType::CustomNotification,
                                                                       NotificationManager::NotificationLevel::PrintInfoNotificationLevel,
                                                                       _L("Your print job has been sent to the device. Printing will "
                                                                          "start shortly.")
                                                                           .ToUTF8()
                                                                           .data());
}

void ZaxeDevice::onPinChanged()
{
    lock_icon->Show(nm->attr->has_pin);
    Layout();
    Refresh();
}

void ZaxeDevice::onLayerChanged()
{
    updateStatusText();
    Layout();
    Refresh();
}

void ZaxeDevice::switch_cam_on()
{
    BOOST_LOG_TRIVIAL(info) << "Trying to open camera stream on: " << nm->name;
    if (capabilities.get_version() >= Semver(3, 3, 80)) {
        wxFileName ffplay(wxStandardPaths::Get().GetExecutablePath());
        wxString   curExecPath(ffplay.GetPath());
#ifdef _WIN32
        wxString ffplay_path = wxString::Format("%s\\ffplay.exe", curExecPath);
        wxString command     = wxString::Format("cmd.exe /c \"\"%s\" tcp://%s:5002 -window_title \"Zaxe %s: %s\" -x 720 -alwaysontop\"",
                                                ffplay_path, nm->ip, boost::to_upper_copy(nm->attr->device_model), nm->name);
        BOOST_LOG_TRIVIAL(info) << __func__ << ": " << command.ToStdString();
        wxExecute(command, wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE);
#else
        wxExecute("nohup " + curExecPath + "/ffplay tcp://" + nm->ip + ":5002 -window_title \"Zaxe " +
                      boost::to_upper_copy(nm->attr->device_model) + ": " + nm->name + "\" -x 720 -alwaysontop",
                  wxEXEC_ASYNC);
#endif
    } else {
        wxMessageBox("Need device firmware version at least v3.3.80 to comply.", "Need firmware update for this feautre.",
                     wxICON_INFORMATION);
    }
}

std::string ZaxeDevice::get_cover_file_name() const
{
    auto model_str = boost::to_lower_copy(nm->attr->device_model);
    boost::replace_all(model_str, "plus", "+");
    if (!capabilities.hasPrinterCover() || model_str == "z3s" || model_str == "z3+" || model_str == "zmaxduex")
        model_str = "z3";

    // A model may be recognised before its card image ships (resources/images/zaxe_printer_<model>.png):
    // use the Z3 image until the file exists, and log the fallback once per model.
    const std::string cover = "zaxe_printer_" + model_str;
    if (model_str != "z3" && !boost::filesystem::exists(Slic3r::var(cover + ".png")) &&
        !boost::filesystem::exists(Slic3r::var(cover + ".svg"))) {
        static std::set<std::string> logged_models;
        if (logged_models.insert(model_str).second)
            BOOST_LOG_TRIVIAL(info) << "No card image " << cover << ".png in resources/images, using zaxe_printer_z3";
        return "zaxe_printer_z3";
    }
    return cover;
}

wxString ZaxeDevice::get_remaining_filament() const
{
    return (nm->states->filamentPresent && nm->attr->has_nfc_spool) ? wxString::Format("~%dm", nm->attr->remaining_filament) : "N/A";
}

void ZaxeDevice::setSelected(bool is_selected)
{
    if (is_selected && !highlight_timer->IsRunning()) {
        highlight_timer->Start(400);
    } else if (!is_selected && highlight_timer->IsRunning()) {
        highlight_timer->Stop();
    }

    highlight_icon->Show(is_selected);
    Layout();
    Refresh();
}

bool ZaxeDevice::isUploadingOnly() const { return nm->states->uploading_zaxe_file && !nm->states->printing; }

bool ZaxeDevice::canCancelUpload() const
{
    // NetworkMachine can abort every upload type, but the button is only offered where the printer
    // is known to drop a partial file: the FW5 file server (HTTPS) writes the file only after the
    // whole body arrived. The Z3 FTP server (FW < 5) initialises and auto-starts whatever it got,
    // which may start the previous job from its temp folder; the HTTP (lite) firmware is not
    // verified. Enable those once their firmware handles a partial upload.
    return isUploadingOnly() && capabilities.getUploadType() == ZaxeDeviceCapabilities::TransferType::HTTPS;
}

void ZaxeDevice::cancelUpload()
{
    // The upload goes to the printer's file server, not through a printer command, so no PIN is asked.
    // The card may be deleted (printer disconnected) while the dialog is open, so the callback
    // holds its own reference to the machine and never touches the card.
    auto machine = nm_owner;
    confirm([machine] { machine->cancelUpload(); }, _L("Cancel upload") + "?");
}

void ZaxeDevice::cancelViaPin()
{
    cmdViaPin([&](const std::string& _pin) { nm->cancel(_pin); }, true);
}

void ZaxeDevice::togglePreheatViaPin()
{
    cmdViaPin([&](const std::string& _pin) { nm->togglePreheat(_pin); });
}

void ZaxeDevice::unloadFilamentViaPin()
{
    cmdViaPin([&](const std::string& _pin) { nm->unloadFilament(_pin); });
}

void ZaxeDevice::pauseViaPin()
{
    cmdViaPin([&](const std::string& _pin) { nm->pause(_pin); });
}

void ZaxeDevice::resumeViaPin()
{
    cmdViaPin([&](const std::string& _pin) { nm->resume(_pin); });
}

void ZaxeDevice::cmdViaPin(std::function<void(const std::string&)> func, bool force_pin)
{
    if ((force_pin || capabilities.has_upload_pin_protection()) && nm->attr->has_pin) {
        auto pin = getPin();
        if (pin.has_value()) {
            func(pin.value());
        }
    } else {
        confirm([&] { func(""); });
    }
}

std::optional<std::string> ZaxeDevice::getPin() const
{
    if (nm->attr->has_pin) {
        RichMessageDialog dialog(GetParent(), _L("Please enter the PIN code before sending a command to the printer."),
                                 _L("XDesktop: Confirmation"), wxICON_QUESTION | wxYES_NO);
        dialog.ShowTextInput(_L("Pin Code"));
        int res = dialog.ShowModal();
        if (res == wxID_YES) {
            return dialog.GetTextInputValue().ToStdString();
        }
    }
    return std::nullopt; // No pin is set, return empty optional
}
} // namespace Slic3r::GUI
