#include "lab/camera_device.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>

#include <fcntl.h>
#include <gio/gio.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace sg::lab {

namespace {

int query(int fd, unsigned long request, void *data) {
    int result;
    do {
        result = ioctl(fd, request, data);
    } while (result < 0 && errno == EINTR);
    return result;
}

bool is_infrared(uint32_t format) {
    switch (format) {
    case V4L2_PIX_FMT_GREY:
    case V4L2_PIX_FMT_Y10:
    case V4L2_PIX_FMT_Y12:
    case V4L2_PIX_FMT_Y16:
        return true;
    default:
        return false;
    }
}

bool has_color(int fd, uint32_t type) {
    for (uint32_t index = 0;; ++index) {
        v4l2_fmtdesc format {};
        format.index = index;
        format.type = type;
        if (query(fd, VIDIOC_ENUM_FMT, &format) < 0) {
            return false;
        }
        if (!is_infrared(format.pixelformat)) {
            return true;
        }
    }
}

bool describe(const std::string &path, CameraDevice &device) {
    const int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    v4l2_capability capability {};
    bool usable = query(fd, VIDIOC_QUERYCAP, &capability) == 0;
    if (usable) {
        const uint32_t caps = capability.capabilities & V4L2_CAP_DEVICE_CAPS
            ? capability.device_caps : capability.capabilities;
        const bool multi = caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE;
        usable = (multi || (caps & V4L2_CAP_VIDEO_CAPTURE)) &&
            (caps & V4L2_CAP_STREAMING) &&
            has_color(fd, multi ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE
                                : V4L2_BUF_TYPE_VIDEO_CAPTURE);
    }
    close(fd);
    if (!usable) {
        return false;
    }
    device.path = path;
    device.name = reinterpret_cast<const char *>(capability.card);
    device.id = device.name + "@" + reinterpret_cast<const char *>(capability.bus_info);
    return true;
}

int device_number(const std::string &path) {
    return std::atoi(path.c_str() + std::string("/dev/video").size());
}

std::string chosen_camera() {
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    GSettingsSchema *schema = source
        ? g_settings_schema_source_lookup(source, "dev.sinty.desktop", TRUE) : nullptr;
    if (!schema) {
        return {};
    }
    std::string id;
    if (g_settings_schema_has_key(schema, "hand-control-camera")) {
        GSettings *settings = g_settings_new_full(schema, nullptr, nullptr);
        gchar *value = g_settings_get_string(settings, "hand-control-camera");
        id = value;
        g_free(value);
        g_object_unref(settings);
    }
    g_settings_schema_unref(schema);
    return id;
}

} // namespace

std::vector<CameraDevice> list_cameras() {
    std::vector<std::string> paths;
    std::error_code failure;
    for (const auto &entry : std::filesystem::directory_iterator("/dev", failure)) {
        const std::string path = entry.path().string();
        if (path.starts_with("/dev/video") && path.size() > 10 &&
            std::all_of(path.begin() + 10, path.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            paths.push_back(path);
        }
    }
    std::sort(paths.begin(), paths.end(), [](const auto &a, const auto &b) {
        return device_number(a) < device_number(b);
    });
    std::vector<CameraDevice> cameras;
    for (const auto &path : paths) {
        CameraDevice device;
        if (describe(path, device)) {
            cameras.push_back(device);
        }
    }
    return cameras;
}

std::string find_camera(const std::vector<CameraDevice> &cameras, const std::string &id) {
    for (const auto &camera : cameras) {
        if (!id.empty() && camera.id == id) {
            return camera.path;
        }
    }
    return cameras.empty() ? std::string() : cameras.front().path;
}

std::string preferred_camera() {
    return find_camera(list_cameras(), chosen_camera());
}

} // namespace sg::lab
