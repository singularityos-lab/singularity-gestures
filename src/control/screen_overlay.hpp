#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <cairo.h>
#include <glib.h>

struct wl_buffer;
struct wl_compositor;
struct wl_display;
struct wl_registry;
struct wl_shm;
struct zwlr_layer_shell_v1;
struct zxdg_output_manager_v1;

namespace sg::control {

struct Rectangle {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

/// A see-through surface over every screen that lets the input through.
class ScreenOverlay {
public:
    using Draw = std::function<void(const Rectangle &screen, cairo_t *cr)>;

    ScreenOverlay(Draw draw, std::function<void()> screens_changed,
                  std::function<void()> closed);
    ~ScreenOverlay();
    ScreenOverlay(const ScreenOverlay &) = delete;
    ScreenOverlay &operator=(const ScreenOverlay &) = delete;

    bool open();

    /// The rectangle that holds every screen.
    Rectangle desktop() const;

    void show();
    void hide();

    /// Draws a new frame on the screens that are ready for one.
    void redraw();

    struct Buffer;
    struct Screen;

private:
    friend struct Screen;
    friend struct OverlayEvents;

    Draw draw_;
    std::function<void()> screens_changed_;
    std::function<void()> closed_;
    wl_display *display_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_compositor *compositor_ = nullptr;
    wl_shm *shm_ = nullptr;
    zwlr_layer_shell_v1 *layer_shell_ = nullptr;
    zxdg_output_manager_v1 *output_manager_ = nullptr;
    std::vector<std::unique_ptr<Screen>> screens_;
    guint source_ = 0;
    bool visible_ = false;
    bool opened_ = false;

    void create_surface(Screen &screen);
    void draw_screen(Screen &screen);
    static gboolean on_readable(gint fd, GIOCondition condition, void *data);
};

} // namespace sg::control
