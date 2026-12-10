/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "cable_screen.h"
#include "dev_env.h"

#include "asset_manager.h"
#include "bindings.h"
#include "network_custody_runtime.h"
#include "rpc_client.h"
#include "token_source.h"
#include "theme.h"
#include "ui_const.h"
#include "usb_link.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace screen {
namespace {

// The subset of the USB composition worth exposing on a 320x170 panel, with
// the endpoint cost of each. Order fixes the bit positions in the selection
// mask, so rows may be relabelled but not reordered without migrating it.
constexpr std::array<GadgetFunction, kGadgetRows> kFunctions = {{
    {"use_HID_KEYBOARD", "Keyboard",     1, false},
    {"use_RNDIS",        "RNDIS net",    2, false},
    {"use_HID_MOUSE",    "Mouse",        1, false},
    {"use_CDC_ECM",      "CDC ECM net",  2, false},
    {"use_HID_RAW",      "Raw HID",      1, false},
    {"use_UMS",          "Mass storage", 2, false},
}};

constexpr int kColumnWidth = 150;
constexpr int kRowPitch    = 15;

// Mirrors the Status screen's resolution of where the service is.
std::string api_base() {
    if (const char* v = dev_getenv("P4WNP1_API")) {
        return v;
    }
    return "http://127.0.0.1:8000";
}

std::string token_path() {
    return service::default_token_path();
}

// Held across a re-render so the result of the last deploy can be shown.
std::string g_last_error;
// What custody did alongside the deploy, shown under the result.
std::string g_custody_note;

// Stored USB presets, fetched once per screen build.
std::vector<std::string> g_usb_presets;
int g_preset_index = 0;
CableAction g_cable_action = CableAction::Compose;

// The mass-storage disk, chosen with D. Flash-drive images first, then CD-ROM
// images, then index -1: an empty drive. Fetched once per screen build, and
// the selection starts at whatever the deployed gadget presents, so ticking
// Mass storage and deploying never silently swaps the disk.
//
// Before this the page could tick Mass storage but not say WHICH disk: the
// deploy carried the previous gadget's ums_settings, which after any non-UMS
// gadget was an empty drive -- a USB disk with no media and no way, on the
// device, to give it one.
std::vector<service::UmsDisk> g_disks;
int g_disk_index = -1;
bool g_disks_listed = false;  // the service answered both listings

constexpr int kUmsRow = 5;  // index of use_UMS in kFunctions
static_assert(kUmsRow < kGadgetRows, "use_UMS must be a row");

bool ums_ticked(int32_t mask) { return (mask & (1 << kUmsRow)) != 0; }

const service::UmsDisk* chosen_disk() {
    return (g_disk_index >= 0 && g_disk_index < static_cast<int>(g_disks.size()))
               ? &g_disks[static_cast<std::size_t>(g_disk_index)]
               : nullptr;
}

// "test.bin, flash drive" / "boot.iso, CD-ROM" / "none (empty drive)".
std::string disk_label() {
    const service::UmsDisk* d = chosen_disk();
    if (!d) {
        return "none (empty drive)";
    }
    return d->file + (d->cdrom ? ", CD-ROM" : ", flash drive");
}

// The toggles, as a selection mask, from the use_* keys the engine reports.
int32_t mask_from_keys(const std::vector<std::string>& on) {
    int32_t mask = 0;
    for (int i = 0; i < kGadgetRows; ++i) {
        for (const auto& key : on) {
            if (key == kFunctions[static_cast<std::size_t>(i)].key) {
                mask |= 1 << i;
            }
        }
    }
    return mask;
}

// "name|1" for a CD-ROM image, "name|0" for a flash drive, "" for an empty
// drive: one string to compare what is chosen with what is deployed.
std::string disk_key(const service::UmsDisk* d) {
    if (!d || d->file.empty()) {
        return "";
    }
    // The engine stores the bare name; an older one may hold a full path.
    const std::size_t slash = d->file.find_last_of('/');
    const std::string base = slash == std::string::npos ? d->file : d->file.substr(slash + 1);
    return base + (d->cdrom ? "|1" : "|0");
}

// Where the listing holds the deployed disk, or -1 (empty, or not listed).
int index_of_disk(const std::string& key) {
    for (std::size_t i = 0; i < g_disks.size(); ++i) {
        if (!key.empty() && disk_key(&g_disks[i]) == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void list_disks(service::RpcClient& client) {
    g_disks.clear();
    const service::Listing flash = client.list_ums_images(false);
    const service::Listing cds = client.list_ums_images(true);
    g_disks_listed = flash.ok && cds.ok;
    for (const auto& n : flash.items) g_disks.push_back({n, false});
    for (const auto& n : cds.items) g_disks.push_back({n, true});
}

// The disk the service last said is in the drive (disk_key form).
std::string g_deployed_disk;

} // namespace


AfterDeploy reconcile_network_after_deploy(service::RpcClient& client) {
    // Read back what is on the cable NOW, rather than trusting what was
    // asked for: a loadout, a preset or a DB restore names its gadget
    // indirectly, and only the engine knows what it became.
    AfterDeploy after;
    after.read = client.deployed_functions(after.on);
    if (!after.read) {
        // Not knowing is not a reason to guess in either direction.
        after.note = "Deployed. Networking not checked: no gadget reading.";
        return after;
    }
    const bool armed = service::carries_network(after.on);
    const service::netcustody::Outcome custody =
        service::netcustody::reconcile_now(service::netcustody::system_effects(), armed);
    after.note = service::netcustody::custody_note(armed, custody);
    return after;
}

void reset_cable_action() {
    g_cable_action = CableAction::Compose;
}

void cycle_disk() {
    const int n = static_cast<int>(g_disks.size());
    if (n == 0) {
        g_disk_index = -1;
        return;
    }
    // -1 (empty) -> 0 -> ... -> n-1 -> -1
    g_disk_index = (g_disk_index + 1 >= n) ? -1 : g_disk_index + 1;
}

int disk_count() { return static_cast<int>(g_disks.size()); }


void deploy_selected(viewmodel::BaseViewModel& view_model) {
    std::vector<std::string> keys;
    const int32_t mask = view_model.gadget_mask();
    for (int i = 0; i < kGadgetRows; ++i) {
        if (mask & (1 << i)) {
            keys.emplace_back(kFunctions[static_cast<std::size_t>(i)].key);
        }
    }

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(8000);  // configfs teardown and rebuild is not instant
    service::UmsDisk empty;
    const service::UmsDisk* disk = chosen_disk();
    // Only claim the disk when the listing worked; otherwise carry what the
    // gadget had, rather than ejecting a disk we simply could not see.
    const service::DeployOutcome out =
        client.deploy_gadget(keys, g_disks_listed ? (disk ? disk : &empty) : nullptr);
    g_last_error = out.error;

    if (out.ok) {
        // The deploy decided whether P4wnP1 now wants the network stack, so
        // this is the moment networking is armed or handed back -- not
        // install time, and not a separate switch the operator has to
        // remember. A keyboard-only gadget gives it back.
        //
        // A custody failure does NOT fail the deploy: the gadget really is
        // deployed, and saying otherwise would be the larger lie. It is
        // reported alongside, because a device whose networking did not come
        // back is something the operator has to know about.
        //
        // Short and in the operator's terms, chosen by direction and by the
        // step that failed (custody_note). Every failure used to read "Wi-Fi
        // left running, as it was" -- including a hand-back whose START
        // failed, which leaves NetworkManager DOWN.
        const bool armed = service::carries_network(keys);
        const service::netcustody::Outcome custody =
            service::netcustody::reconcile_now(service::netcustody::system_effects(), armed);
        g_custody_note = service::netcustody::custody_note(armed, custody);
    }

    view_model.set_deploy_state(out.ok ? 3 : 4);
}

bool selection_carries_network(const viewmodel::BaseViewModel& view_model) {
    const int32_t mask = const_cast<viewmodel::BaseViewModel&>(view_model).gadget_mask();
    std::vector<std::string> keys;
    for (int i = 0; i < kGadgetRows; ++i) {
        if (mask & (1 << i)) {
            keys.emplace_back(kFunctions[static_cast<std::size_t>(i)].key);
        }
    }
    return service::carries_network(keys);
}

bool selection_over_budget(const viewmodel::BaseViewModel& view_model) {
    const int32_t mask = const_cast<viewmodel::BaseViewModel&>(view_model).gadget_mask();
    int used = 0;
    for (int i = 0; i < kGadgetRows; ++i) {
        if (mask & (1 << i)) {
            used += kFunctions[static_cast<std::size_t>(i)].cost;
        }
    }
    return used > kEndpointBudget;
}

CableAction cable_action() { return g_cable_action; }

int usb_preset_count() {
    return static_cast<int>(g_usb_presets.size());
}

void arm_usb_preset(viewmodel::BaseViewModel& view_model) {
    if (g_usb_presets.empty() || view_model.deploy_state() != 0) {
        return;
    }
    g_cable_action = CableAction::Preset;
    view_model.set_deploy_state(1);
}

void cycle_usb_preset(int direction) {
    if (g_usb_presets.empty()) return;
    const int n = static_cast<int>(g_usb_presets.size());
    g_preset_index = (g_preset_index + direction + n) % n;
}

void confirm_usb_preset(viewmodel::BaseViewModel& view_model) {
    if (g_preset_index < 0 || g_preset_index >= static_cast<int>(g_usb_presets.size())) {
        g_last_error = "no preset selected";
        g_cable_action = CableAction::Compose;
        view_model.set_deploy_state(4);
        return;
    }

    const std::string& name = g_usb_presets[static_cast<std::size_t>(g_preset_index)];
    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(8000);
    const service::ActionOutcome out = client.deploy_stored_usb_settings(name);
    g_last_error = out.error;
    g_custody_note.clear();

    if (out.ok) {
        // A preset is a gadget deploy like any other: networking custody
        // follows what it brought up, and the toggles follow the cable. They
        // used to keep showing the composition from before the preset.
        const AfterDeploy after = reconcile_network_after_deploy(client);
        if (after.read) {
            view_model.set_gadget_mask(mask_from_keys(after.on));
        }
        // One line fits the band, and what custody did is the part the
        // operator cannot see for themselves.
        g_custody_note = after.note.empty() ? "Applied USB preset: " + name : after.note;
    }
    g_cable_action = CableAction::Compose;
    view_model.set_deploy_state(out.ok ? 3 : 4);
}


CableScreen::CableScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
}

CableScreen::~CableScreen() {
    // A timer that outlived the page would fire against a destroyed object.
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
    if (link_timer_) {
        lv_timer_delete(link_timer_);
        link_timer_ = nullptr;
    }
}

void CableScreen::poll_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<CableScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->poll();
    }
}

void CableScreen::link_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<CableScreen*>(lv_timer_get_user_data(timer));
    if (self) {
        self->refresh_link();
    }
}

// Follow the cable while the page is open. Only when idle: a question or a
// result on the band belongs to the owner until they answer or dismiss it,
// and a deploy in flight is the page's own.
void CableScreen::poll() {
    if (view_model().deploy_state() != 0 || g_cable_action != CableAction::Compose) {
        return;
    }
    service::RpcClient client(api_base(), token_path());
    // Short: this runs on the UI thread, and a stalled service must not make
    // the keys lag. A missed reading is simply tried again next time.
    client.set_timeout_ms(600);
    std::vector<std::string> on;
    if (!client.deployed_functions(on)) {
        return;
    }
    const int32_t fresh = mask_from_keys(on);
    bool changed = fresh != deployed_mask_;
    const int32_t selection = view_model().gadget_mask();
    const int32_t next = follow_cable(selection, deployed_mask_, fresh);
    deployed_mask_ = fresh;

    service::UmsDisk now;
    if (client.deployed_ums(now)) {
        const std::string key = disk_key(&now);
        if (key != g_deployed_disk) {
            // The disk follows the cable on the same terms as the toggles:
            // a choice the owner made with D and has not deployed is kept.
            const bool disk_untouched = disk_key(chosen_disk()) == g_deployed_disk;
            g_deployed_disk = key;
            if (disk_untouched) {
                if (!key.empty() && index_of_disk(key) < 0) {
                    list_disks(client);  // an image added since the page opened
                }
                g_disk_index = index_of_disk(key);
            }
            changed = true;
        }
    }

    if (next != selection) {
        view_model().set_gadget_mask(next);  // the observer redraws
    }
    else if (changed) {
        render();  // the footer says whether the toggles match the cable
    }
}

// Redraw when the computer on the other end comes or goes: the footer and the
// result of a deploy both say whether one is there.
void CableScreen::refresh_link() {
    const int link = static_cast<int>(service::read_usb_link());
    if (link == shown_link_) {
        return;
    }
    shown_link_ = link;
    render();
}

void CableScreen::state_changed(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<CableScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

void CableScreen::build_content(lv_obj_t* content) {
    content_ = content;

    service::RpcClient client(api_base(), token_path());
    client.set_timeout_ms(1500);
    const service::Listing presets = client.list_stored_usb_settings();
    if (presets.ok) {
        g_usb_presets = presets.items;
    }
    g_preset_index = 0;
    // A page entered fresh asks nothing yet; a preset question left over from
    // the last visit must not become the next Enter's question.
    g_cable_action = CableAction::Compose;

    // Start from what is REALLY on the cable. The selection used to start
    // from a built-in Keyboard + RNDIS every time, so the page showed two
    // functions while the engine was running four (RNDIS, CDC ECM, keyboard,
    // mouse) and the web console, correctly, said so. Re-read on every visit:
    // a deploy from the web console changes it behind this page's back.
    //
    // While the page stays open, poll() keeps following it (kCablePollMs).
    std::vector<std::string> on;
    deployed_mask_ = -1;
    if (client.deployed_functions(on)) {
        deployed_mask_ = mask_from_keys(on);
        if (view_model().deploy_state() == 0) {
            view_model().set_gadget_mask(deployed_mask_);
        }
    }

    g_disk_index = -1;
    list_disks(client);
    service::UmsDisk now;
    g_deployed_disk.clear();
    if (client.deployed_ums(now)) {
        g_deployed_disk = disk_key(&now);
        g_disk_index = index_of_disk(g_deployed_disk);
    }
    shown_link_ = static_cast<int>(service::read_usb_link());

    lv_subject_add_observer_obj(view_model().gadget_mask_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().gadget_cursor_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().deploy_state_subject(), state_changed, content, this);
    lv_subject_add_observer_obj(view_model().dark_mode_subject(), state_changed, content, this);

    render();
    poll_timer_ = lv_timer_create(poll_timer_cb, kCablePollMs, this);
    link_timer_ = lv_timer_create(link_timer_cb, service::kUsbLinkPollMs, this);
}

void CableScreen::render() {
    using namespace view;

    if (!content_ || !lv_obj_is_valid(content_)) {
        return;
    }
    lv_obj_clean(content_);

    const bool dark = lv_subject_get_int(view_model().dark_mode_subject()) != 0;
    const ThemePalette p = palette(dark);
    const int32_t mask = view_model().gadget_mask();
    const int32_t cursor = view_model().gadget_cursor();

    int used = 0;
    for (int i = 0; i < kGadgetRows; ++i) {
        if (mask & (1 << i)) {
            used += kFunctions[static_cast<std::size_t>(i)].cost;
        }
    }
    const bool over = used > kEndpointBudget;

    auto* f_label = assets().load_standard_font(metric::kTextLabel, app::StandardFontWeight::Regular);
    auto* f_value = assets().load_standard_font(metric::kTextValue, app::StandardFontWeight::Bold);
    auto* f_note  = assets().load_standard_font(metric::kTextNote, app::StandardFontWeight::Regular);
    const auto face = [](lv_font_t* f) -> const lv_font_t* {
        return f ? f : &lv_font_montserrat_12;
    };

    // --- the meter ---------------------------------------------------------
    // With the confirm band up there are 74px above it, and the normal layout
    // needs 91: the band covered half of row two and all of row three, so the
    // operator was asked "Deploy?" without seeing what. Pack the meter tighter
    // instead, keeping every row in view.
    const bool band_up = view_model().deploy_state() != 0;
    const int caption_y = band_up ? 1 : 6;
    const int meter_y   = band_up ? 18 : 24;
    const int meter_h   = band_up ? 5 : 7;
    const int rule_y    = band_up ? 26 : 38;
    const int rows_y    = band_up ? 28 : 46;
    static_assert(28 + 3 * kRowPitch <= kContentHeight - kBandHeight,
                  "the packed grid must end above the band");
    auto* caption = lv_label_create(content_);
    lv_label_set_text(caption, "USB endpoints");
    lv_obj_set_style_text_font(caption, face(f_label), 0);
    lv_obj_set_style_text_color(caption, p.text_secondary, 0);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, metric::kGutter, caption_y);

    char tally[24];
    std::snprintf(tally, sizeof(tally), "%d of %d", used, kEndpointBudget);
    auto* count = lv_label_create(content_);
    lv_label_set_text(count, tally);
    lv_obj_set_style_text_font(count, face(f_value), 0);
    lv_obj_set_style_text_color(count, over ? p.error : p.text, 0);
    lv_obj_align(count, LV_ALIGN_TOP_RIGHT, -metric::kGutter, caption_y);

    // One segment per endpoint. A spent endpoint is filled and a free one is
    // an outline, so the shape carries the reading and colour is not doing the
    // work alone.
    constexpr int kSegGap = 3;
    const int track = kScreenWidth - (metric::kGutter * 2);
    const int seg_w = (track - (kSegGap * (kEndpointBudget - 1))) / kEndpointBudget;
    for (int i = 0; i < kEndpointBudget; ++i) {
        auto* seg = lv_obj_create(content_);
        lv_obj_remove_style_all(seg);
        lv_obj_set_size(seg, seg_w, meter_h);
        lv_obj_set_style_radius(seg, 2, 0);
        lv_obj_align(seg, LV_ALIGN_TOP_LEFT, metric::kGutter + i * (seg_w + kSegGap), meter_y);
        if (i < used) {
            lv_obj_set_style_bg_color(seg, over ? p.error : p.shine, 0);
            lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        }
        else {
            lv_obj_set_style_border_color(seg, p.border, 0);
            lv_obj_set_style_border_width(seg, metric::kHairline, 0);
            lv_obj_set_style_bg_opa(seg, LV_OPA_TRANSP, 0);
        }
    }

    auto* rule = lv_obj_create(content_);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, track, metric::kHairline);
    lv_obj_set_style_bg_color(rule, p.border, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_align(rule, LV_ALIGN_TOP_LEFT, metric::kGutter, rule_y);

    // --- the functions, two columns with toggle switches --------------------
    constexpr int kToggleW  = 18;
    constexpr int kToggleH  = 9;
    constexpr int kKnobSz   = 5;
    constexpr int kPipSz    = 4;
    const int label_h   = lv_font_get_line_height(face(f_label));
    const int toggle_vy = (label_h - kToggleH) / 2;
    const int pip_vy    = (label_h - kPipSz) / 2;

    for (int i = 0; i < kGadgetRows; ++i) {
        const auto& fn = kFunctions[static_cast<std::size_t>(i)];
        const bool on = (mask & (1 << i)) != 0;
        const bool here = (i == cursor);
        const int col = i / 3;
        const int row = i % 3;
        const int x = metric::kGutter + col * kColumnWidth;
        const int y = rows_y + row * kRowPitch;

        // The band and the cost pips share one right edge, so the pips sit
        // INSIDE the band with a margin. They were placed 12 px from the
        // column edge against a band that ended 9 px from it: the last pip
        // straddled the band's edge, which on the device read as the
        // highlight not covering the row.
        constexpr int kBandRight = 4;              // column edge -> band edge
        constexpr int kPipInset  = kBandRight + 6; // column edge -> last pip's right
        if (here) {
            make_selection_band(content_, x - 3, y, kColumnWidth + 3 - kBandRight,
                                face(f_value), p.brass);
        }

        // Toggle switch: a capsule track with a sliding knob.
        auto* sw_track = lv_obj_create(content_);
        lv_obj_remove_style_all(sw_track);
        lv_obj_set_size(sw_track, kToggleW, kToggleH);
        lv_obj_set_style_radius(sw_track, kToggleH / 2, 0);
        lv_obj_align(sw_track, LV_ALIGN_TOP_LEFT, x, y + toggle_vy);
        if (on) {
            lv_obj_set_style_bg_color(sw_track, p.brass, 0);
            lv_obj_set_style_bg_opa(sw_track, LV_OPA_COVER, 0);
        } else {
            lv_obj_set_style_border_color(sw_track, p.text_disabled, 0);
            lv_obj_set_style_border_width(sw_track, 1, 0);
            lv_obj_set_style_bg_opa(sw_track, LV_OPA_TRANSP, 0);
        }

        auto* sw_knob = lv_obj_create(content_);
        lv_obj_remove_style_all(sw_knob);
        lv_obj_set_size(sw_knob, kKnobSz, kKnobSz);
        lv_obj_set_style_radius(sw_knob, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(sw_knob, LV_OPA_COVER, 0);
        const int ky = y + toggle_vy + (kToggleH - kKnobSz) / 2;
        if (on) {
            lv_obj_set_style_bg_color(sw_knob, p.background, 0);
            lv_obj_align(sw_knob, LV_ALIGN_TOP_LEFT,
                         x + kToggleW - kKnobSz - 2, ky);
        } else {
            lv_obj_set_style_bg_color(sw_knob, p.text_disabled, 0);
            lv_obj_align(sw_knob, LV_ALIGN_TOP_LEFT, x + 2, ky);
        }

        auto* name = lv_label_create(content_);
        lv_label_set_text(name, fn.label);
        lv_obj_set_style_text_font(name, on ? face(f_value) : face(f_label), 0);
        lv_obj_set_style_text_color(name, on ? p.text : p.text_secondary, 0);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, x + kToggleW + 4, y);

        // Endpoint cost as pip dots, right-aligned in the column.
        for (int pip = 0; pip < fn.cost; ++pip) {
            auto* dot = lv_obj_create(content_);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, kPipSz, kPipSz);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, on ? p.brass : p.border, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_align(dot, LV_ALIGN_TOP_LEFT,
                         x + kColumnWidth - kPipInset - kPipSz - (fn.cost - 1 - pip) * 7,
                         y + pip_vy);
        }
    }

    // --- what the selection means, or what just happened -------------------
    const int32_t deploy_state = view_model().deploy_state();
    const auto link = shown_link_ >= 0 ? static_cast<service::UsbLink>(shown_link_)
                                       : service::UsbLink::Unknown;

    const char* message = nullptr;
    lv_color_t tone = p.text_disabled;
    std::string preset_prompt;
    switch (deploy_state) {
        case 1:
            if (g_cable_action == CableAction::Preset &&
                g_preset_index >= 0 &&
                g_preset_index < static_cast<int>(g_usb_presets.size())) {
                // Bounds-checked: the list is re-fetched on every page build
                // and may come back shorter, or empty.
                const std::string& pname = g_usb_presets[static_cast<std::size_t>(g_preset_index)];
                preset_prompt = "Load USB preset \"" + pname + "\"?";
                message = preset_prompt.c_str();
                tone = p.brass;
            } else if (ums_ticked(mask) && g_disks_listed) {
                preset_prompt = "Deploy with disk " + disk_label() + "?";
                message = preset_prompt.c_str();
                tone = p.brass;
            } else {
                message = selection_carries_network(view_model())
                              ? "Deploy? USB re-enumerates and NetworkManager pauses."
                              : "Deploy? The host's USB link re-enumerates.";
                tone = p.brass;
            }
            break;
        case 2: message = "Deploying..."; tone = p.text_secondary; break;
        case 3:
            if (!g_custody_note.empty()) {
                message = g_custody_note.c_str();
                tone = p.success;
            } else if (link == service::UsbLink::Connected) {
                message = "Deployed. The computer sees the new gadget.";
                tone = p.success;
            } else {
                // It said "the host sees the new gadget" with no computer
                // plugged in at all.
                preset_prompt = std::string("Deployed; ") + service::usb_link_action(link);
                message = preset_prompt.c_str();
                tone = p.warning;
            }
            break;
        case 4:
            message = g_last_error.empty() ? "The deploy was refused." : g_last_error.c_str();
            tone = p.error;
            break;
        default:
            if (over) {
                message = "Over budget. Turn something off before deploying.";
                tone = p.error;
            } else if (ums_ticked(mask) || cursor == kUmsRow) {
                // The disk line, whenever mass storage is on or under the
                // cursor: the one setting this page has beyond on and off.
                if (!g_disks_listed) {
                    message = "Disk: the service did not list images.";
                    tone = p.warning;
                } else if (g_disks.empty()) {
                    message = "Disk: no images yet. Add one in the web console.";
                    tone = p.warning;
                } else {
                    preset_prompt = "Disk: " + disk_label() + "   D change";
                    message = preset_prompt.c_str();
                    tone = ums_ticked(mask) ? p.text_secondary : p.text_disabled;
                }
            } else if (deployed_mask_ >= 0 && mask == deployed_mask_) {
                // What is on the cable now, and whether a computer is on the
                // other end of it: the page's toggles ARE the cable here.
                preset_prompt = std::string("On the cable, ") + service::usb_link_summary(link);
                if (!g_usb_presets.empty()) {
                    preset_prompt += "   L presets";
                }
                message = preset_prompt.c_str();
                tone = link == service::UsbLink::Connected ? p.success : p.text_secondary;
            } else if (deployed_mask_ >= 0) {
                message = "Changed here, not deployed yet. Enter deploys it.";
                tone = p.text_secondary;
            } else if (!g_usb_presets.empty()) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%d stored USB preset%s.  L to load.",
                              static_cast<int>(g_usb_presets.size()),
                              g_usb_presets.size() == 1 ? "" : "s");
                preset_prompt = buf;
                message = preset_prompt.c_str();
                tone = p.text_disabled;
            } else {
                message = "Not deployed. Nothing has changed on the host.";
                tone = p.text_disabled;
            }
            break;
    }

    if (deploy_state == 0) {
        // Idle: a quiet footer line under the rows.
        auto* foot = lv_label_create(content_);
        lv_label_set_text(foot, message);
        lv_obj_set_style_text_font(foot, face(f_note), 0);
        lv_obj_set_style_text_color(foot, tone, 0);
        lv_obj_set_width(foot, kScreenWidth - (metric::kGutter * 2));
        lv_label_set_long_mode(foot, LV_LABEL_LONG_DOT);
        lv_obj_align(foot, LV_ALIGN_BOTTOM_LEFT, metric::kGutter, -2);
        return;
    }

    // Anything else is a moment that wants the operator's attention, so it is
    // an opaque band rather than text floating over the rows it would
    // otherwise collide with.
    auto* band = lv_obj_create(content_);
    lv_obj_remove_style_all(band);
    lv_obj_set_size(band, kScreenWidth, kBandHeight);
    lv_obj_set_style_bg_color(band, p.surface, 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(band, p.border, 0);
    lv_obj_set_style_border_width(band, metric::kHairline, 0);
    lv_obj_set_style_border_side(band, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_pad_all(band, 0, 0);
    lv_obj_clear_flag(band, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(band, LV_ALIGN_BOTTOM_MID, 0, 0);

    auto* text = lv_label_create(band);
    lv_label_set_text(text, message);
    lv_obj_set_style_text_font(text, face(f_note), 0);
    lv_obj_set_style_text_color(text, tone, 0);
    lv_obj_set_width(text, kScreenWidth - (metric::kGutter * 2));
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    // An explicit single-line height is what makes LONG_DOT actually clip.
    // Without it the label is content-sized, a long message wraps to a second
    // line, and that line prints straight through the key hints below -- which
    // is how "Apply airgap? ..." came out overlapping "Y yes  N cancel".
    lv_obj_set_height(text, band_line_height(face(f_note)));
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 0));

    if (deploy_state == 1) {
        auto* keys = lv_label_create(band);
        if (g_cable_action == CableAction::Preset && g_usb_presets.size() > 1) {
            lv_label_set_text(keys, "Y load    N cancel    \xE2\x86\x90\xE2\x86\x92 cycle");
        } else if (g_cable_action == CableAction::Preset) {
            lv_label_set_text(keys, "Y load    N cancel");
        } else {
            lv_label_set_text(keys, "Y deploy    N cancel");
        }
        lv_obj_set_style_text_font(keys, face(f_note), 0);
        lv_obj_set_style_text_color(keys, p.text_secondary, 0);
        lv_obj_align(keys, LV_ALIGN_TOP_LEFT, metric::kGutter, band_line_y(face(f_note), 1));
    }
}

} // namespace screen
