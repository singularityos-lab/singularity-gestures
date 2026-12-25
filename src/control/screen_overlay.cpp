#include "control/screen_overlay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include <glib-unix.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#define namespace namespace_
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#include "xdg-output-unstable-v1-client-protocol.h"

namespace sg::control {

struct ScreenOverlay::Buffer {
    wl_buffer *handle = nullptr;
    cairo_surface_t *surface = nullptr;
    void *pixels = nullptr;
    size_t size = 0;
    int width = 0;
    int height = 0;
    bool busy = false;
    cairo_rectangle_int_t drawn {};

    ~Buffer() {
        release();
    }

    void release() {
        if (handle) {
            wl_buffer_destroy(handle);
        }
        if (surface) {
            cairo_surface_destroy(surface);
        }
        if (pixels) {
            munmap(pixels, size);
        }
        handle = nullptr;
        surface = nullptr;
        pixels = nullptr;
        busy = false;
        drawn = {};
    }

    bool allocate(wl_shm *shm, int buffer_width, int buffer_height);
};

struct ScreenOverlay::Screen {
    ScreenOverlay *owner = nullptr;
    uint32_t name = 0;
    wl_output *output = nullptr;
    zxdg_output_v1 *details = nullptr;
    wl_surface *surface = nullptr;
    zwlr_layer_surface_v1 *layer = nullptr;
    wl_callback *frame = nullptr;
    Rectangle area {};
    int scale = 1;
    bool configured = false;
    std::array<Buffer, 2> buffers {};

    ~Screen() {
        close();
        if (details) {
            zxdg_output_v1_destroy(details);
        }
        if (output) {
            wl_output_release(output);
        }
    }

    void close() {
        if (frame) {
            wl_callback_destroy(frame);
        }
        if (layer) {
            zwlr_layer_surface_v1_destroy(layer);
        }
        if (surface) {
            wl_surface_destroy(surface);
        }
        for (auto &buffer : buffers) {
            buffer.release();
        }
        frame = nullptr;
        layer = nullptr;
        surface = nullptr;
        configured = false;
    }
};

struct OverlayEvents {
    using Screen = ScreenOverlay::Screen;
    using Buffer = ScreenOverlay::Buffer;

    static void buffer_release(void *data, wl_buffer *) {
        static_cast<Buffer *>(data)->busy = false;
    }

    static void frame_done(void *data, wl_callback *callback, uint32_t) {
        wl_callback_destroy(callback);
        static_cast<Screen *>(data)->frame = nullptr;
    }

    static void layer_configure(void *data, zwlr_layer_surface_v1 *layer,
                                uint32_t serial, uint32_t width,
                                uint32_t height) {
        auto *screen = static_cast<Screen *>(data);
        zwlr_layer_surface_v1_ack_configure(layer, serial);
        if (width > 0 && height > 0) {
            screen->area.width = static_cast<int>(width);
            screen->area.height = static_cast<int>(height);
        }
        screen->configured = true;
        if (!screen->frame) {
            screen->owner->draw_screen(*screen);
        }
    }

    static void layer_closed(void *data, zwlr_layer_surface_v1 *) {
        static_cast<Screen *>(data)->close();
    }

    static void output_geometry(void *, wl_output *, int32_t, int32_t, int32_t,
                                int32_t, int32_t, const char *, const char *,
                                int32_t) {}

    static void output_mode(void *, wl_output *, uint32_t, int32_t, int32_t,
                            int32_t) {}

    static void output_scale(void *data, wl_output *, int32_t scale) {
        static_cast<Screen *>(data)->scale = std::max(scale, 1);
    }

    static void output_name(void *, wl_output *, const char *) {}

    static void output_description(void *, wl_output *, const char *) {}

    static void output_done(void *data, wl_output *) {
        auto *screen = static_cast<Screen *>(data);
        auto *owner = screen->owner;
        if (!owner->opened_) {
            return;
        }
        if (owner->visible_ && !screen->surface) {
            owner->create_surface(*screen);
        }
        owner->screens_changed_();
    }

    static void details_position(void *data, zxdg_output_v1 *, int32_t x,
                                 int32_t y) {
        auto *screen = static_cast<Screen *>(data);
        screen->area.x = x;
        screen->area.y = y;
    }

    static void details_size(void *data, zxdg_output_v1 *, int32_t width,
                             int32_t height) {
        auto *screen = static_cast<Screen *>(data);
        screen->area.width = width;
        screen->area.height = height;
    }

    static void details_done(void *, zxdg_output_v1 *) {}

    static void details_text(void *, zxdg_output_v1 *, const char *) {}

    static void global(void *data, wl_registry *registry, uint32_t name,
                       const char *interface, uint32_t version);
    static void global_remove(void *data, wl_registry *, uint32_t name);
};

namespace {

const wl_buffer_listener buffer_listener {
    .release = OverlayEvents::buffer_release,
};

const wl_callback_listener frame_listener {
    .done = OverlayEvents::frame_done,
};

const zwlr_layer_surface_v1_listener layer_listener {
    .configure = OverlayEvents::layer_configure,
    .closed = OverlayEvents::layer_closed,
};

const wl_output_listener output_listener {
    .geometry = OverlayEvents::output_geometry,
    .mode = OverlayEvents::output_mode,
    .done = OverlayEvents::output_done,
    .scale = OverlayEvents::output_scale,
    .name = OverlayEvents::output_name,
    .description = OverlayEvents::output_description,
};

const zxdg_output_v1_listener details_listener {
    .logical_position = OverlayEvents::details_position,
    .logical_size = OverlayEvents::details_size,
    .done = OverlayEvents::details_done,
    .name = OverlayEvents::details_text,
    .description = OverlayEvents::details_text,
};

const wl_registry_listener registry_listener {
    .global = OverlayEvents::global,
    .global_remove = OverlayEvents::global_remove,
};

cairo_rectangle_int_t join(const cairo_rectangle_int_t &a,
                           const cairo_rectangle_int_t &b) {
    if (a.width <= 0 || a.height <= 0) {
        return b;
    }
    if (b.width <= 0 || b.height <= 0) {
        return a;
    }
    const int left = std::min(a.x, b.x);
    const int top = std::min(a.y, b.y);
    return {left, top, std::max(a.x + a.width, b.x + b.width) - left,
            std::max(a.y + a.height, b.y + b.height) - top};
}

} // namespace

bool ScreenOverlay::Buffer::allocate(wl_shm *shm, int buffer_width,
                                     int buffer_height) {
    release();
    const int stride = cairo_format_stride_for_width(
        CAIRO_FORMAT_ARGB32, buffer_width);
    const size_t bytes = static_cast<size_t>(stride) * buffer_height;
    const int fd = memfd_create("hand-control-overlay", MFD_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        ::close(fd);
        return false;
    }
    void *mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED,
                        fd, 0);
    if (mapped == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    pixels = mapped;
    size = bytes;
    width = buffer_width;
    height = buffer_height;
    wl_shm_pool *pool = wl_shm_create_pool(shm, fd, static_cast<int>(bytes));
    handle = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
                                       WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    ::close(fd);
    wl_buffer_add_listener(handle, &buffer_listener, this);
    surface = cairo_image_surface_create_for_data(
        static_cast<unsigned char *>(pixels), CAIRO_FORMAT_ARGB32, width,
        height, stride);
    return true;
}

void OverlayEvents::global(void *data, wl_registry *registry, uint32_t name,
                           const char *interface, uint32_t version) {
    auto *overlay = static_cast<ScreenOverlay *>(data);
    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
        overlay->compositor_ = static_cast<wl_compositor *>(wl_registry_bind(
            registry, name, &wl_compositor_interface, std::min(version, 4u)));
    } else if (std::strcmp(interface, wl_shm_interface.name) == 0) {
        overlay->shm_ = static_cast<wl_shm *>(
            wl_registry_bind(registry, name, &wl_shm_interface, 1));
    } else if (std::strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        overlay->layer_shell_ = static_cast<zwlr_layer_shell_v1 *>(
            wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1));
    } else if (std::strcmp(interface,
                           zxdg_output_manager_v1_interface.name) == 0) {
        overlay->output_manager_ = static_cast<zxdg_output_manager_v1 *>(
            wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface,
                             std::min(version, 3u)));
    } else if (std::strcmp(interface, wl_output_interface.name) == 0 &&
               version >= 3) {
        auto screen = std::make_unique<Screen>();
        screen->owner = overlay;
        screen->name = name;
        screen->output = static_cast<wl_output *>(wl_registry_bind(
            registry, name, &wl_output_interface, std::min(version, 4u)));
        wl_output_add_listener(screen->output, &output_listener, screen.get());
        if (overlay->opened_) {
            screen->details = zxdg_output_manager_v1_get_xdg_output(
                overlay->output_manager_, screen->output);
            zxdg_output_v1_add_listener(screen->details, &details_listener,
                                        screen.get());
        }
        overlay->screens_.push_back(std::move(screen));
    }
}

void OverlayEvents::global_remove(void *data, wl_registry *, uint32_t name) {
    auto *overlay = static_cast<ScreenOverlay *>(data);
    auto &screens = overlay->screens_;
    const auto gone = std::find_if(screens.begin(), screens.end(),
        [name](const auto &screen) { return screen->name == name; });
    if (gone == screens.end()) {
        return;
    }
    screens.erase(gone);
    overlay->screens_changed_();
}

ScreenOverlay::ScreenOverlay(Draw draw, std::function<void()> screens_changed,
                             std::function<void()> closed)
    : draw_(std::move(draw)), screens_changed_(std::move(screens_changed)),
      closed_(std::move(closed)) {}

ScreenOverlay::~ScreenOverlay() {
    if (source_) {
        g_source_remove(source_);
    }
    screens_.clear();
    if (output_manager_) {
        zxdg_output_manager_v1_destroy(output_manager_);
    }
    if (layer_shell_) {
        zwlr_layer_shell_v1_destroy(layer_shell_);
    }
    if (shm_) {
        wl_shm_destroy(shm_);
    }
    if (compositor_) {
        wl_compositor_destroy(compositor_);
    }
    if (registry_) {
        wl_registry_destroy(registry_);
    }
    if (display_) {
        wl_display_disconnect(display_);
    }
}

bool ScreenOverlay::open() {
    display_ = wl_display_connect(nullptr);
    if (!display_) {
        return false;
    }
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registry_listener, this);
    if (wl_display_roundtrip(display_) < 0 || !compositor_ || !shm_ ||
        !layer_shell_ || !output_manager_) {
        return false;
    }
    for (auto &screen : screens_) {
        screen->details = zxdg_output_manager_v1_get_xdg_output(
            output_manager_, screen->output);
        zxdg_output_v1_add_listener(screen->details, &details_listener,
                                    screen.get());
    }
    if (wl_display_roundtrip(display_) < 0) {
        return false;
    }
    opened_ = true;
    source_ = g_unix_fd_add(wl_display_get_fd(display_),
        static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
        on_readable, this);
    return true;
}

Rectangle ScreenOverlay::desktop() const {
    if (screens_.empty()) {
        return {0, 0, 1, 1};
    }
    cairo_rectangle_int_t all {};
    for (const auto &screen : screens_) {
        const Rectangle &area = screen->area;
        all = join(all, {area.x, area.y, area.width, area.height});
    }
    return {all.x, all.y, std::max(all.width, 1), std::max(all.height, 1)};
}

void ScreenOverlay::create_surface(Screen &screen) {
    screen.surface = wl_compositor_create_surface(compositor_);
    wl_region *nothing = wl_compositor_create_region(compositor_);
    wl_surface_set_input_region(screen.surface, nothing);
    wl_region_destroy(nothing);
    screen.layer = zwlr_layer_shell_v1_get_layer_surface(
        layer_shell_, screen.surface, screen.output,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "singularity-hand-control");
    zwlr_layer_surface_v1_set_anchor(screen.layer,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(screen.layer, -1);
    zwlr_layer_surface_v1_add_listener(screen.layer, &layer_listener, &screen);
    wl_surface_commit(screen.surface);
}

void ScreenOverlay::show() {
    if (visible_ || !opened_) {
        return;
    }
    visible_ = true;
    for (auto &screen : screens_) {
        if (!screen->surface) {
            create_surface(*screen);
        }
    }
    wl_display_flush(display_);
}

void ScreenOverlay::hide() {
    if (!visible_) {
        return;
    }
    visible_ = false;
    for (auto &screen : screens_) {
        screen->close();
    }
    wl_display_flush(display_);
}

void ScreenOverlay::redraw() {
    if (!visible_) {
        return;
    }
    for (auto &screen : screens_) {
        if (screen->configured && !screen->frame) {
            draw_screen(*screen);
        }
    }
    wl_display_flush(display_);
}

void ScreenOverlay::draw_screen(Screen &screen) {
    const int width = screen.area.width * screen.scale;
    const int height = screen.area.height * screen.scale;
    if (width <= 0 || height <= 0) {
        return;
    }
    const auto free = std::find_if(screen.buffers.begin(), screen.buffers.end(),
        [](const Buffer &buffer) { return !buffer.busy; });
    if (free == screen.buffers.end()) {
        return;
    }
    Buffer &buffer = *free;
    const Buffer &other = screen.buffers[free == screen.buffers.begin() ? 1 : 0];
    const bool fresh = !buffer.handle || buffer.width != width ||
        buffer.height != height;
    if (fresh && !buffer.allocate(shm_, width, height)) {
        return;
    }

    cairo_surface_t *drawing = cairo_recording_surface_create(
        CAIRO_CONTENT_COLOR_ALPHA, nullptr);
    cairo_t *cr = cairo_create(drawing);
    draw_(screen.area, cr);
    cairo_destroy(cr);
    double x = 0.0;
    double y = 0.0;
    double ink_width = 0.0;
    double ink_height = 0.0;
    cairo_recording_surface_ink_extents(drawing, &x, &y, &ink_width,
                                        &ink_height);
    cairo_rectangle_int_t ink {};
    if (ink_width > 0.0 && ink_height > 0.0) {
        const int left = std::clamp(
            static_cast<int>(std::floor(x)) * screen.scale, 0, width);
        const int top = std::clamp(
            static_cast<int>(std::floor(y)) * screen.scale, 0, height);
        const int right = std::clamp(
            static_cast<int>(std::ceil(x + ink_width)) * screen.scale, 0, width);
        const int bottom = std::clamp(
            static_cast<int>(std::ceil(y + ink_height)) * screen.scale, 0, height);
        ink = {left, top, right - left, bottom - top};
    }
    const cairo_rectangle_int_t stale = join(buffer.drawn, ink);
    const cairo_rectangle_int_t changed = join(join(stale, other.drawn),
        fresh ? cairo_rectangle_int_t {0, 0, width, height}
              : cairo_rectangle_int_t {});
    if (changed.width <= 0 || changed.height <= 0) {
        cairo_surface_destroy(drawing);
        return;
    }

    cr = cairo_create(buffer.surface);
    cairo_rectangle(cr, stale.x, stale.y, stale.width, stale.height);
    cairo_clip(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_scale(cr, screen.scale, screen.scale);
    cairo_set_source_surface(cr, drawing, 0.0, 0.0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(drawing);
    cairo_surface_flush(buffer.surface);
    buffer.drawn = ink;
    buffer.busy = true;

    screen.frame = wl_surface_frame(screen.surface);
    wl_callback_add_listener(screen.frame, &frame_listener, &screen);
    wl_surface_set_buffer_scale(screen.surface, screen.scale);
    wl_surface_attach(screen.surface, buffer.handle, 0, 0);
    wl_surface_damage_buffer(screen.surface, changed.x, changed.y,
                             changed.width, changed.height);
    wl_surface_commit(screen.surface);
}

gboolean ScreenOverlay::on_readable(gint, GIOCondition condition, void *data) {
    auto *self = static_cast<ScreenOverlay *>(data);
    if ((condition & G_IO_IN) && wl_display_dispatch(self->display_) >= 0) {
        wl_display_flush(self->display_);
        return G_SOURCE_CONTINUE;
    }
    self->source_ = 0;
    self->closed_();
    return G_SOURCE_REMOVE;
}

} // namespace sg::control
