#include "lab/camera_device.hpp"

#include <cassert>

int main() {
    using sg::lab::CameraDevice;
    using sg::lab::find_camera;
    const std::vector<CameraDevice> cameras {
        {"/dev/video0", "Integrated", "Integrated@usb-1"},
        {"/dev/video4", "Desk", "Desk@usb-2"},
    };
    assert(find_camera({}, "").empty());
    assert(find_camera({}, "Desk@usb-2").empty());
    assert(find_camera(cameras, "") == "/dev/video0");
    assert(find_camera(cameras, "Desk@usb-2") == "/dev/video4");
    assert(find_camera(cameras, "Unplugged@usb-9") == "/dev/video0");
    return 0;
}
