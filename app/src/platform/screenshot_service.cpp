/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "screenshot_service.h"

#include "lvgl.h"

#include <fcntl.h>
#include <unistd.h>
#include <png.h>

#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace platform::screenshot {

namespace {
// Whether anything on the top layer is actually visible. The toast, the help
// popup and the walkthrough are built once at start and then hidden, so the
// layer always HAS children; snapshotting it whenever it did meant a second
// full-screen render for every mirror frame, of a layer showing nothing.
bool top_layer_showing(lv_obj_t* top) {
    if (!top) {
        return false;
    }
    const uint32_t count = lv_obj_get_child_count(top);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t* child = lv_obj_get_child(top, static_cast<int32_t>(i));
        if (child && !lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN)) {
            return true;
        }
    }
    return false;
}
} // namespace
namespace {

std::filesystem::path screenshot_directory() {
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / "Pictures" / "Screenshots";
    }
#if !defined(_WIN32)
    if (const passwd* user = getpwuid(getuid()); user && user->pw_dir && user->pw_dir[0] != '\0') {
        return std::filesystem::path(user->pw_dir) / "Pictures" / "Screenshots";
    }
#endif
    // No home, no screenshot. The fallback was /tmp/Screenshots, a folder any
    // local user can create first (or symlink), for frames that can show a
    // Wi-Fi password and its QR code.
    return {};
}

std::string timestamp_filename() {
    const auto now = std::chrono::system_clock::now();
    const auto timestamp = std::chrono::system_clock::to_time_t(now);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  now.time_since_epoch()) %
                              1000;

    std::tm local_time{};
#if defined(_WIN32)
    localtime_s(&local_time, &timestamp);
#else
    localtime_r(&timestamp, &local_time);
#endif

    char buffer[48]{};
    std::snprintf(buffer,
                  sizeof(buffer),
                  "p4wnp1_panel_%04d%02d%02d_%02d%02d%02d_%03d.png",
                  local_time.tm_year + 1900,
                  local_time.tm_mon + 1,
                  local_time.tm_mday,
                  local_time.tm_hour,
                  local_time.tm_min,
                  local_time.tm_sec,
                  static_cast<int>(milliseconds.count()));
    return buffer;
}

bool write_png(const std::filesystem::path& path,
               const lv_draw_buf_t* snapshot,
               std::string& error) {
    if (!snapshot || !snapshot->data || snapshot->header.cf != LV_COLOR_FORMAT_ARGB8888) {
        error = "Invalid LVGL snapshot";
        return false;
    }

    // 0600 from creation, never over an existing file and never through a
    // symlink: a frame can carry the hotspot password or the join QR.
#if !defined(_WIN32)
    const int fd = ::open(path.string().c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE* file = fd >= 0 ? ::fdopen(fd, "wb") : nullptr;
    if (!file && fd >= 0) {
        ::close(fd);
    }
#else
    FILE* file = std::fopen(path.string().c_str(), "wb");
#endif
    if (!file) {
        error = "Unable to open PNG file";
        return false;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info) {
        if (png) {
            png_destroy_write_struct(&png, nullptr);
        }
        std::fclose(file);
        error = "Unable to initialize PNG encoder";
        return false;
    }

    // Everything with a destructor is made BEFORE setjmp: libpng reports an
    // error by longjmp, and jumping back over a live std::vector skips its
    // destructor, which C++ leaves undefined.
    const auto width = static_cast<png_uint_32>(snapshot->header.w);
    const auto height = static_cast<png_uint_32>(snapshot->header.h);
    std::vector<uint8_t> row(static_cast<std::size_t>(width) * 4U);

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        std::fclose(file);
        error = "PNG encoding failed";
        return false;
    }

    png_init_io(png, file);
    png_set_IHDR(png,
                 info,
                 width,
                 height,
                 8,
                 PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    const auto* source = static_cast<const uint8_t*>(snapshot->data);
    for (png_uint_32 y = 0; y < height; ++y) {
        const auto* source_row = source + static_cast<std::size_t>(y) * snapshot->header.stride;
        for (png_uint_32 x = 0; x < width; ++x) {
            const auto* bgra = source_row + static_cast<std::size_t>(x) * 4U;
            auto* rgba = row.data() + static_cast<std::size_t>(x) * 4U;
            rgba[0] = bgra[2];
            rgba[1] = bgra[1];
            rgba[2] = bgra[0];
            rgba[3] = bgra[3];
        }
        png_write_row(png, row.data());
    }

    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    std::fclose(file);
    return true;
}

// Alpha-composite `over` onto `base` in place (both ARGB8888, same size). Used
// to fold the top layer -- where overlays like the help popup, the first-run
// walkthrough and toasts live -- onto the screen snapshot, so a capture matches
// what is actually on the display rather than just the loaded screen.
void composite_over(lv_draw_buf_t* base, const lv_draw_buf_t* over) {
    if (!base || !over) {
        return;
    }
    if (base->header.w != over->header.w || base->header.h != over->header.h) {
        return;
    }
    const uint32_t width = base->header.w;
    const uint32_t height = base->header.h;
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t* base_row = base->data + static_cast<std::size_t>(y) * base->header.stride;
        const uint8_t* over_row = over->data + static_cast<std::size_t>(y) * over->header.stride;
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t* bp = base_row + static_cast<std::size_t>(x) * 4U;
            const uint8_t* op = over_row + static_cast<std::size_t>(x) * 4U;
            const uint8_t alpha = op[3];
            if (alpha == 0) {
                continue;
            }
            if (alpha == 255) {
                bp[0] = op[0];
                bp[1] = op[1];
                bp[2] = op[2];
                bp[3] = 255;
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                bp[k] = static_cast<uint8_t>((op[k] * alpha + bp[k] * (255 - alpha)) / 255);
            }
            bp[3] = 255;
        }
    }
}

} // namespace

CaptureResult capture_active_screen() {
    CaptureResult result;
    auto* screen = lv_screen_active();
    if (!screen) {
        result.error = "No active screen";
        return result;
    }

    const auto directory = screenshot_directory();
    if (directory.empty()) {
        result.error = "No home folder to save screenshots in";
        return result;
    }
    std::error_code filesystem_error;
    const bool existed = std::filesystem::exists(directory, filesystem_error);
    std::filesystem::create_directories(directory, filesystem_error);
    if (!existed && !filesystem_error) {
        // Ours: private. An existing folder is the owner's to set.
        std::filesystem::permissions(directory, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, filesystem_error);
    }
    if (filesystem_error) {
        result.error = "Unable to create screenshot directory: " + filesystem_error.message();
        return result;
    }

    const auto path = directory / timestamp_filename();
    lv_draw_buf_t* snapshot = lv_snapshot_take(screen, LV_COLOR_FORMAT_ARGB8888);
    if (!snapshot) {
        result.error = "LVGL snapshot failed";
        return result;
    }

    // Fold in anything showing on the top layer (help popup, first-run
    // walkthrough, toasts).
    if (lv_obj_t* top = lv_layer_top(); top_layer_showing(top)) {
        if (lv_draw_buf_t* overlay = lv_snapshot_take(top, LV_COLOR_FORMAT_ARGB8888)) {
            composite_over(snapshot, overlay);
            lv_draw_buf_destroy(overlay);
        }
    }

    result.success = write_png(path, snapshot, result.error);
    lv_draw_buf_destroy(snapshot);
    if (result.success) {
        result.path = path.string();
    }
    return result;
}

bool capture_rgb(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height) {
    auto* screen = lv_screen_active();
    if (!screen) {
        return false;
    }
    lv_draw_buf_t* snapshot = lv_snapshot_take(screen, LV_COLOR_FORMAT_ARGB8888);
    if (!snapshot) {
        return false;
    }
    if (lv_obj_t* top = lv_layer_top(); top_layer_showing(top)) {
        if (lv_draw_buf_t* overlay = lv_snapshot_take(top, LV_COLOR_FORMAT_ARGB8888)) {
            composite_over(snapshot, overlay);
            lv_draw_buf_destroy(overlay);
        }
    }
    width = snapshot->header.w;
    height = snapshot->header.h;
    rgb.resize(static_cast<std::size_t>(width) * height * 3U);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* src = snapshot->data + static_cast<std::size_t>(y) * snapshot->header.stride;
        uint8_t* dst = rgb.data() + static_cast<std::size_t>(y) * width * 3U;
        for (uint32_t x = 0; x < width; ++x) {
            dst[x * 3U + 0] = src[x * 4U + 2];  // BGRA -> RGB
            dst[x * 3U + 1] = src[x * 4U + 1];
            dst[x * 3U + 2] = src[x * 4U + 0];
        }
    }
    lv_draw_buf_destroy(snapshot);
    return true;
}

namespace {
void png_append(png_structp png, png_bytep data, png_size_t length) {
    auto* out = static_cast<std::vector<uint8_t>*>(png_get_io_ptr(png));
    out->insert(out->end(), data, data + length);
}
void png_flush_noop(png_structp) {}
} // namespace

bool encode_png_rgb(const std::vector<uint8_t>& rgb, uint32_t width, uint32_t height,
                    std::vector<uint8_t>& out) {
    if (width == 0 || height == 0 || rgb.size() != static_cast<std::size_t>(width) * height * 3U) {
        return false;
    }
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info) {
        if (png) {
            png_destroy_write_struct(&png, nullptr);
        }
        return false;
    }
    out.clear();
    // Room for the whole image up front. png_append runs inside libpng, which
    // is C: an allocation failing there would throw through it.
    out.reserve(rgb.size() + rgb.size() / 8 + 4096);
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        out.clear();
        return false;
    }
    png_set_write_fn(png, &out, png_append, png_flush_noop);
    // Fast, not small: this runs twice a second on the CM0 while a browser
    // watches, and a 320x170 UI compresses well even at level 1.
    png_set_compression_level(png, 1);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    for (uint32_t y = 0; y < height; ++y) {
        png_write_row(png, const_cast<png_bytep>(rgb.data() + static_cast<std::size_t>(y) * width * 3U));
    }
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return true;
}

} // namespace platform::screenshot
