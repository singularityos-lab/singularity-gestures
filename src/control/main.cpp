#include "control/overlay.hpp"
#include "core/runtime_paths.hpp"
#include "lab/camera_device.hpp"

#include <cstdio>
#include <string>

int main(int argc, char **argv) {
    if (argc == 2 && std::string(argv[1]) == "--cameras") {
        for (const auto &camera : sg::lab::list_cameras()) {
            std::printf("%s\t%s\n", camera.id.c_str(), camera.name.c_str());
        }
        return 0;
    }
    sg::control::OverlayApplication application(
        sg::runtime_directory().string());
    return application.run(argc, argv);
}
