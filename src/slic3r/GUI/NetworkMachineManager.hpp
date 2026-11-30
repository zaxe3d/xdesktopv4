#pragma once

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/algorithm/string.hpp>

#include "../Utils/BroadcastReceiver.hpp"
#include "../Utils/NetworkMachine.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/TextInput.hpp"
#include "libslic3r/Semver.hpp"
#include "ZaxeDevice.hpp"
#include "libslic3r/Format/ZaxeArchive.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <unordered_map>

#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/timer.h>

namespace Slic3r {

class BroadcastReceiver; // forward declaration.

namespace GUI {
class NetworkMachineManager : public wxPanel
{
public:
    NetworkMachineManager(wxWindow* parent, wxSize size);
    virtual ~NetworkMachineManager();

    void enablePrintNowButton(bool enable);
    void addMachine(std::string ip, int port, std::string id);
    // Removes the card (if any) and the connection for ip, e.g. when a custom IP is deleted.
    void removeMachine(const std::string& ip);
    // Returns the machine if it is shown on a card (compared by pointer, never dereferenced), else nullptr.
    std::shared_ptr<NetworkMachine> findMachine(const NetworkMachine* machine) const;
    // Re-runs discovery now: re-binds the broadcast receiver, drops finished connections and
    // retries custom IPs that are not connected.
    void refresh();

    wxPanel* scrolledArea() { return scrolled_area; }
    std::shared_ptr<ZaxeArchive> get_archive(bool support_multiplate, bool force_reset);

    enum class PrintMode { SinglePlate, AllPlates };
    bool print(NetworkMachine* machine, PrintMode mode);

    void setSelected(NetworkMachine* machine);

private:
    enum class FilterState { SHOW_AVAILABLE, SHOW_BUSY, SHOW_ALL };

    wxPanel* createFilterArea();
    wxPanel* createWarningArea();
    wxPanel* createScrolledArea();

    void applyFilters();

    // slots
    void onBroadcastReceived(wxCommandEvent& event);
    void onMachineOpen(MachineEvent& event);
    void onMachineClose(MachineEvent& event);
    void onMachineMessage(MachineNewMessageEvent& event);
    void onMachineAvatarReady(wxCommandEvent& event);
    void onDiscoveryTimer(wxTimerEvent& event);

    void restartBroadcastReceiver();
    void connectCustomIPs();
    ZaxeDevice* findCard(const NetworkMachine* machine) const;
    // The machine on the card at selected_ip, or nullptr; follows a reconnect of that printer.
    std::shared_ptr<NetworkMachine> selectedMachine();

    void checkVersions();
    bool prepare_archive(PrintMode mode);

    std::unique_ptr<BroadcastReceiver>       broadcast_receiver;
    std::unique_ptr<NetworkMachineContainer> network_machine_container;

    // UI
    Button*     available_btn{nullptr};
    Button*     busy_btn{nullptr};
    Button*     all_btn{nullptr};
    wxPanel*    scrolled_area{nullptr};
    wxBoxSizer* warning_sizer{nullptr};
    TextInput*  search_ctrl{nullptr};
    Button*     refresh_btn{nullptr};

    // Discovery watchdog
    wxTimer                               discovery_timer;
    std::chrono::steady_clock::time_point last_broadcast_time;

    std::unordered_map<std::string, ZaxeDevice*> device_map;
    std::weak_ptr<NetworkMachine>                selected_machine; // set by setSelected(), checked by print().
    std::string                                  selected_ip;      // the selection is kept by ip, so it survives a reconnect.

    ZaxeDevice* dragging_zaxe_device{nullptr};

    bool        print_enable{false};
    FilterState filter_state{FilterState::SHOW_ALL};

    std::shared_ptr<ZaxeArchive> archive{nullptr};
};
} // namespace GUI
} // namespace Slic3r
