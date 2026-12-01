#pragma once

#include <wx/bitmap.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/textctrl.h>
#include <wx/timer.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "Widgets/Label.hpp"
#include "Widgets/ProgressBar.hpp"
#include "Widgets/RoundedRectangle.hpp"
#include "Widgets/Button.hpp"

#include "../Utils/NetworkMachine.hpp"
#include "../Utils/ZaxeDeviceCapabilities.hpp"
#include "I18N.hpp"
#include "libslic3r/Semver.hpp"
#include "libslic3r/Format/ZaxeArchive.hpp"

namespace Slic3r::GUI {
class ZaxeDevice : public wxPanel
{
public:
    ZaxeDevice(std::shared_ptr<NetworkMachine> _nm, wxWindow* parent, wxPoint pos = wxDefaultPosition, wxSize size = wxDefaultSize);
    ~ZaxeDevice();

    // The machine shown by this card; the card keeps it alive.
    const std::shared_ptr<NetworkMachine>& machine() const { return nm_owner; }

    void updateStates();
    void updateProgressValue();
    void onPrintButtonStateChanged(bool print_enable, std::shared_ptr<ZaxeArchive> archive);

    void onPrintDenied();
    void onAvatarReady();
    void onTemperatureUpdate();
    void onUploadDone();
    void onPinChanged();
    void onLayerChanged();

    bool     isBusy();
    void     setName(const string& name);
    wxString getName() const;

    void setMaterialLabel(const std::string& material_label);
    void setFilamentPresent(bool present);
    void setNozzle(const std::string& nozzle);
    void setFileStart();

    bool has(const wxString& search_text);

    bool print(std::shared_ptr<ZaxeArchive> archive);

    void setSelected(bool is_selected);

private:
    std::shared_ptr<NetworkMachine> nm_owner; // keeps nm alive as long as the card exists.
    NetworkMachine* nm;
    wxTimer*        timer;
    wxTimer*        highlight_timer;

    Button*           model_btn{nullptr};
    Button*           model_btn_expanded{nullptr};
    Label*            device_name{nullptr};
    wxTextCtrl*       device_name_ctrl{nullptr};
    Button*           expand_btn{nullptr};
    wxBitmap          default_avatar;
    wxStaticBitmap*   avatar{nullptr};
    RoundedRectangle* avatar_rect{nullptr};
    Label*            status_title{nullptr};
    Label*            status_desc{nullptr};
    Button*           status_desc_icon{nullptr};
    Button*           print_btn{nullptr};
    ProgressBar*      progress_bar{nullptr};
    Label*            progress_label{nullptr};
    wxPanel*          progress_line{nullptr};
    Button*           pause_btn{nullptr};
    Button*           resume_btn{nullptr};
    Button*           stop_btn{nullptr};
    Button*           preheat_btn{nullptr};
    Button*           say_hi_btn{nullptr};
    Button*           unload_btn{nullptr};
    Button*           camera_btn{nullptr};
    Button*           toggle_leds_btn{nullptr};
    Label*            material_val{nullptr};
    Label*            nozzle_val{nullptr};
    Label*            nozzle_temp_val{nullptr};
    Label*            plate_temp_val{nullptr};
    Label*            printing_file{nullptr};
    Label*            printing_file_val{nullptr};
    Label*            printing_time{nullptr};
    Label*            printing_time_val{nullptr};
    Label*            remaining_filament{nullptr};
    Label*            remaining_filament_val{nullptr};
    wxSizer*          detailed_info_sizer{nullptr};
    Label*            version{nullptr};
    Button*           highlight_icon{nullptr};
    Button*           lock_icon{nullptr};

    bool device_name_ctrl_visible{false};
    bool is_expanded{false};
    bool is_file_name_visible{false};
    bool is_print_btn_visible{false};

    ZaxeDeviceCapabilities capabilities;

    enum class PrintBtnMode { Print, Prepare };
    PrintBtnMode print_btn_mode{PrintBtnMode::Prepare};

    void     onTimer(wxTimerEvent& event);
    wxSizer* createHeader();
    void     createAvatar();
    wxSizer* createStateInfo();
    wxSizer* createPrintButton();
    void     createProgressLine();
    wxSizer* createIconButtons();
    wxSizer* createVersionInfoSizer();
    wxSizer* createDetailedInfo();
    wxPanel* createSeperator();

    void updateProgressLine();
    void updateTimer();
    void updatePrintButton();
    void updateStatusText();
    void updateAvatar();
    void updateIconButtons();
    void updatePrintInfo();

    void applyDeviceName();
    void toggleDeviceNameWidgets();

    void confirm(std::function<void()> cb, const wxString& question = _L("Are you sure?"));
    bool isUploadingOnly() const; // a file is being sent and no print is running.
    bool canCancelUpload() const; // the running upload may be cancelled from the card.
    void cancelUpload();
    void cancelViaPin();
    void togglePreheatViaPin();
    void unloadFilamentViaPin();
    void pauseViaPin();
    void resumeViaPin();
    void cmdViaPin(std::function<void(const std::string&)> func, bool force_pin = false);
    std::optional<std::string> getPin() const;

    void        switch_cam_on();
    std::string get_cover_file_name() const;

    wxString get_remaining_filament() const;
};
} // namespace Slic3r::GUI
