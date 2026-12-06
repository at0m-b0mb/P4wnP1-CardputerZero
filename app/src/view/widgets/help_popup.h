/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_model.h"
#include "base_widget.h"

#include <array>
#include <cstddef>

namespace app {
class AssetManager;
}

namespace viewmodel {
class BaseViewModel;
}

namespace view::widgets {

class HelpPopup : public BaseWidgets {
public:
    HelpPopup(lv_obj_t* parent,
              viewmodel::BaseViewModel& view_model,
              app::AssetManager& assets);

    // The most rows any page's help table has. help_popup.cpp checks every
    // table against it at compile time.
    static constexpr std::size_t kMaxRows = 6;

    void build() override;
    void show(model::AppPage page);
    void hide();
    bool visible() const;

private:
    struct RowWidgets {
        lv_obj_t* row{nullptr};
        lv_obj_t* key{nullptr};
        lv_obj_t* action{nullptr};
    };

    void update_rows(model::AppPage page);
    void apply_theme();
    static void backdrop_clicked_cb(lv_event_t* event);
    static void theme_observer_cb(lv_observer_t* observer, lv_subject_t* subject);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* panel_{nullptr};
    lv_obj_t* title_{nullptr};
    lv_obj_t* page_badge_{nullptr};
    lv_obj_t* footer_{nullptr};
    lv_obj_t* rows_box_{nullptr};
    // As many rows as the longest page table (Network has six). It held five,
    // so the sixth -- Network's "Y / N" -- was silently never drawn.
    std::array<RowWidgets, kMaxRows> rows_{};
};

} // namespace view::widgets
