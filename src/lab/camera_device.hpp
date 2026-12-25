#pragma once

#include <string>
#include <vector>

namespace sg::lab {

struct CameraDevice {
    std::string path;
    std::string name;
    std::string id;
};

// The color cameras of the computer. Infrared cameras and the metadata nodes
// that come with a webcam are left out.
std::vector<CameraDevice> list_cameras();

// The camera with the given id, or the first one when it is empty or missing.
std::string find_camera(const std::vector<CameraDevice> &cameras, const std::string &id);

// The camera chosen in the desktop settings, or the first one.
std::string preferred_camera();

} // namespace sg::lab
