/*
 * SPDX-FileCopyrightText: 2026 at0m-b0mb
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The engine installer: shown before anything else when the engine that
 * ships inside this package is not installed (or is newer than the one that
 * is). Four cards, the walkthrough's size and style:
 *
 *   Overview  -- every package it needs, which are already on the device and
 *                which will download; Enter installs
 *   Password  -- the owner's password, masked, sent once to sudo -S
 *   Working   -- one progress bar, what is happening now, each package lit as
 *                it lands
 *   Done / Failed -- the engine running, or one plain reason and Try again
 *
 * Nothing is installed without the Enter on the first card and the password
 * on the second (no password card when sudo needs none). The install itself
 * is packaging/install-engine.sh; see service/engine_installer.h.
 */

#pragma once

#include "base_widget.h"
#include "child_proc.h"
#include "engine_installer.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace app {
class AssetManager;
}

namespace viewmodel {
class BaseViewModel;
}

namespace view::widgets {

class EngineSetup : public BaseWidgets {
public:
    // installed == true when the engine went in. Called once, when the card
    // closes for any reason.
    using CloseFn = std::function<void(bool installed)>;

    EngineSetup(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~EngineSetup() override;

    void build() override;
    void set_on_close(CloseFn fn) { on_close_ = std::move(fn); }

    // Show it for this bundle; `need` says install or update.
    void show(const service::engine::Bundle& bundle, service::engine::Need need);
    bool visible() const;
    bool busy() const { return page_ == Page::Working; }
    // The password card is up: no remote keys, no remote frames, no
    // screenshots (dots still give the length away, and a remote could type).
    bool takes_password() const { return visible() && page_ == Page::Password; }
    bool handle_key(uint32_t key);

private:
    enum class Page { Overview, Password, Working, Done, Reboot, Failed };
    enum class Item { Here, Download, Working, Done };

    struct Row {
        std::string name;
        Item state{Item::Here};
        bool engine{false};
    };

    void close(bool installed);
    void go(Page page);
    void render();
    void render_overview();
    void render_password();
    void render_working();
    void render_result();
    void refresh_working();     // the parts of Working that change, in place
    void start_install();
    void on_line(const std::string& line);
    void finish_run();
    void apply_theme();
    void set_password_mode(bool on);
    int step_count() const { return needs_password_ ? 3 : 2; }

    static void poll_cb(lv_timer_t* timer);
    static void theme_observer_cb(lv_observer_t* observer, lv_subject_t* subject);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_{nullptr};
    lv_obj_t* badge_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* footer_{nullptr};
    lv_obj_t* rank_box_{nullptr};
    std::string footer_spec_;
    int progress_{0};
    int progress_count_{1};
    void set_footer(const std::string& spec);
    void set_progress(int index, int count);
    void show_word_badge();

    // Working page parts updated in place, so the bar can animate.
    lv_obj_t* status_label_{nullptr};
    lv_obj_t* bar_{nullptr};
    lv_obj_t* percent_label_{nullptr};
    std::vector<std::pair<lv_obj_t*, size_t>> dots_;   // dot object, row index

    Page page_{Page::Overview};
    service::engine::Bundle bundle_{};
    service::engine::Need need_{service::engine::Need::Install};
    std::vector<Row> rows_;
    int here_count_{0};
    int download_count_{0};
    bool needs_password_{true};
    std::string password_;
    std::string password_error_;

    service::Proc proc_;
    lv_timer_t* poll_timer_{nullptr};
    bool said_hello_{false};
    std::string phase_{"install"};   // update | install | start
    int percent_{0};
    std::string status_;
    std::string result_version_;
    std::string fail_code_;
    std::string fail_text_;

    CloseFn on_close_{};
};

} // namespace view::widgets
