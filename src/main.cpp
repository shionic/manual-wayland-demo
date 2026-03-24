#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

#include "xdg-shell-client-protocol.h"

struct AppState {
    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    wl_surface* surface = nullptr;
    xdg_wm_base* wm_base = nullptr;
    xdg_surface* xdg_surface = nullptr;
    xdg_toplevel* xdg_toplevel = nullptr;
    wl_buffer* buffer = nullptr;
    void* shm_data = nullptr;
    int shm_fd = -1;
    int width = 640;
    int height = 480;
    bool need_redraw = false;
    bool configured = false;
    bool running = true;
};

static int create_tmp_shm_file() {
    std::string path = "/tmp/manual-wayland-shm-XXXXXX";
    int fd = mkstemp(path.data());
    if (fd < 0) {
        return -1;
    }
    unlink(path.c_str());
    return fd;
}

static void destroy_buffer(AppState& app) {
    if (app.buffer) {
        wl_buffer_destroy(app.buffer);
        app.buffer = nullptr;
    }
    if (app.shm_data) {
        munmap(app.shm_data, static_cast<size_t>(app.width) * static_cast<size_t>(app.height) * 4u);
        app.shm_data = nullptr;
    }
    if (app.shm_fd >= 0) {
        close(app.shm_fd);
        app.shm_fd = -1;
    }
}

static bool create_buffer(AppState& app) {
    destroy_buffer(app);

    const int stride = app.width * 4;
    const int size = stride * app.height;

    app.shm_fd = create_tmp_shm_file();
    if (app.shm_fd < 0) {
        std::cerr << "Failed to create temporary SHM file: " << std::strerror(errno) << std::endl;
        return false;
    }

    if (ftruncate(app.shm_fd, size) < 0) {
        std::cerr << "ftruncate failed: " << std::strerror(errno) << std::endl;
        destroy_buffer(app);
        return false;
    }

    app.shm_data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, app.shm_fd, 0);
    if (app.shm_data == MAP_FAILED) {
        app.shm_data = nullptr;
        std::cerr << "mmap failed: " << std::strerror(errno) << std::endl;
        destroy_buffer(app);
        return false;
    }

    auto* pixels = static_cast<uint32_t*>(app.shm_data);
    for (int y = 0; y < app.height; ++y) {
        for (int x = 0; x < app.width; ++x) {
            const uint8_t r = static_cast<uint8_t>((x * 255) / app.width);
            const uint8_t g = static_cast<uint8_t>((y * 255) / app.height);
            const uint8_t b = 0x80;
            pixels[y * app.width + x] = 0xff000000u | (static_cast<uint32_t>(r) << 16u) |
                                        (static_cast<uint32_t>(g) << 8u) | static_cast<uint32_t>(b);
        }
    }

    wl_shm_pool* pool = wl_shm_create_pool(app.shm, app.shm_fd, size);
    app.buffer = wl_shm_pool_create_buffer(pool, 0, app.width, app.height, stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);

    if (!app.buffer) {
        std::cerr << "Failed to create wl_buffer." << std::endl;
        destroy_buffer(app);
        return false;
    }

    return true;
}

static void handle_wm_base_ping(void* data, xdg_wm_base* wm_base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static constexpr xdg_wm_base_listener wm_base_listener = {
    .ping = handle_wm_base_ping,
};

static void handle_xdg_surface_configure(void* data, xdg_surface* surface, uint32_t serial) {
    auto* app = static_cast<AppState*>(data);
    xdg_surface_ack_configure(surface, serial);

    app->need_redraw = true;
    app->configured = true;
}

static constexpr xdg_surface_listener xdg_surface_listener_impl = {
    .configure = handle_xdg_surface_configure,
};

static void handle_toplevel_configure(void* data, xdg_toplevel* toplevel, int32_t width, int32_t height,
                                      wl_array* states) {
    auto* app = static_cast<AppState*>(data);
    (void)toplevel;
    (void)states;

    if (width > 0 && height > 0 && (width != app->width || height != app->height)) {
        app->width = width;
        app->height = height;
        app->need_redraw = true;
    }
}

static void handle_toplevel_close(void* data, xdg_toplevel* toplevel) {
    (void)toplevel;
    auto* app = static_cast<AppState*>(data);
    app->running = false;
}

static constexpr xdg_toplevel_listener xdg_toplevel_listener_impl = {
    .configure = handle_toplevel_configure,
    .close = handle_toplevel_close,
};

static void handle_registry_global(void* data, wl_registry* registry, uint32_t name,
                                   const char* interface, uint32_t version) {
    auto* app = static_cast<AppState*>(data);

    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(registry, name, &wl_compositor_interface, std::min(version, 4u)));
    } else if (std::strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = static_cast<wl_shm*>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
    } else if (std::strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app->wm_base = static_cast<xdg_wm_base*>(
            wl_registry_bind(registry, name, &xdg_wm_base_interface, std::min(version, 1u)));
        xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
    }
}

static void handle_registry_global_remove(void* data, wl_registry* registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static constexpr wl_registry_listener registry_listener = {
    .global = handle_registry_global,
    .global_remove = handle_registry_global_remove,
};

static AppState* g_app_for_signal = nullptr;

static void signal_handler(int signum) {
    if ((signum == SIGINT || signum == SIGTERM) && g_app_for_signal != nullptr) {
        g_app_for_signal->running = false;
    }
}

int main() {
    AppState app;
    g_app_for_signal = &app;
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    app.display = wl_display_connect(nullptr);
    if (!app.display) {
        std::cerr << "Failed to connect to Wayland display." << std::endl;
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.wm_base || !app.shm) {
        std::cerr << "Required Wayland globals are missing (wl_compositor/xdg_wm_base/wl_shm)." << std::endl;
        return 1;
    }

    app.surface = wl_compositor_create_surface(app.compositor);
    app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
    xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener_impl, &app);

    app.xdg_toplevel = xdg_surface_get_toplevel(app.xdg_surface);
    xdg_toplevel_add_listener(app.xdg_toplevel, &xdg_toplevel_listener_impl, &app);
    xdg_toplevel_set_title(app.xdg_toplevel, "Manual Wayland Window");
    xdg_toplevel_set_app_id(app.xdg_toplevel, "manual-wayland.example");

    wl_surface_commit(app.surface);

    while (app.running) {
        if (app.need_redraw && app.configured) {
            if (!create_buffer(app)) {
                break;
            }
            wl_surface_attach(app.surface, app.buffer, 0, 0);
            wl_surface_damage_buffer(app.surface, 0, 0, app.width, app.height);
            wl_surface_commit(app.surface);
            app.need_redraw = false;
        }

        if (wl_display_dispatch(app.display) == -1) {
            if (errno == EINTR) {
                continue;
            }
            std::cerr << "Wayland dispatch failed: " << std::strerror(errno) << std::endl;
            break;
        }
    }

    destroy_buffer(app);

    if (app.xdg_toplevel) {
        xdg_toplevel_destroy(app.xdg_toplevel);
    }
    if (app.xdg_surface) {
        xdg_surface_destroy(app.xdg_surface);
    }
    if (app.surface) {
        wl_surface_destroy(app.surface);
    }
    if (app.wm_base) {
        xdg_wm_base_destroy(app.wm_base);
    }
    if (app.shm) {
        wl_shm_destroy(app.shm);
    }
    if (app.compositor) {
        wl_compositor_destroy(app.compositor);
    }
    if (app.registry) {
        wl_registry_destroy(app.registry);
    }
    if (app.display) {
        wl_display_disconnect(app.display);
    }

    return 0;
}
