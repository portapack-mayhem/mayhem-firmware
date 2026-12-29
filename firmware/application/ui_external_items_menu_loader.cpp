#include "ui_external_items_menu_loader.hpp"

#include "sd_card.hpp"
#include "file_path.hpp"
#include "ui_standalone_view.hpp"
#include "baseband_api.hpp"

#include "i2cdevmanager.hpp"
#include "i2cdev_ppmod.hpp"
#include "core_control.hpp"

namespace ui {

namespace {
std::string bundled_app_name;
size_t bundled_offset = 0;

bool is_valid_bundle_trailer(const standalone_bundle_trailer_t& t, size_t total_size) {
    if (t.magic != STANDALONE_BUNDLE_TRAILER_MAGIC) return false;
    if (t.app_size < sizeof(standalone_application_information_t)) return false;
    if (t.bb_offset < t.app_size || (t.bb_offset - t.app_size) >= 128U || (t.bb_offset & 3U) != 0U) return false;
    if (t.bb_size < 0x40U || t.bb_size > portapack::memory::map::m4_code.size()) return false;
    if (t.bb_offset > total_size || t.bb_size > (total_size - t.bb_offset)) return false;
    const size_t min_total = t.bb_offset + t.bb_size + sizeof(standalone_bundle_trailer_t);
    return (min_total <= total_size) && ((total_size - min_total) < 128U);
}

void relocate_standalone_app(uint8_t* app_image, size_t app_size) {
    const uint32_t max_reloc = 0xADB10000U + static_cast<uint32_t>(portapack::memory::map::standalone_app.size());
    for (size_t i = 0; i < app_size / 4U; ++i) {
        uint32_t* ptr = reinterpret_cast<uint32_t*>(&app_image[i * 4U]);
        if (*ptr >= 0xADB10000U && *ptr < max_reloc) {
            *ptr = *ptr - 0xADB10000U + reinterpret_cast<uint32_t>(app_image);
        }
    }
}

inline std::filesystem::path external_app_path(const std::string& app_name) {
    return apps_dir / std::filesystem::path{app_name + ".ppma"};
}

// Copies the baseband bundled after the app code into m4_code; the file position must be at m4_app_offset.
bool copy_bundled_baseband(File& app, size_t m4_app_offset, uint32_t& checksum) {
    const size_t file_size = app.size();
    if (m4_app_offset >= file_size)
        return false;
    if ((file_size - m4_app_offset) > portapack::memory::map::m4_code.size())
        return false;

    for (size_t file_read_index = m4_app_offset; file_read_index < file_size;) {
        size_t bytes_to_read = std::filesystem::max_file_block_size;

        // not aligned
        if ((file_read_index % std::filesystem::max_file_block_size) != 0)
            bytes_to_read = std::filesystem::max_file_block_size - (file_read_index % std::filesystem::max_file_block_size);

        const size_t remaining = file_size - file_read_index;
        if (bytes_to_read > remaining)
            bytes_to_read = remaining;

        auto target_memory = reinterpret_cast<void*>(portapack::memory::map::m4_code.base() + (file_read_index - m4_app_offset));

        auto readResult = app.read(target_memory, bytes_to_read);
        if (!readResult || readResult.value() != bytes_to_read)
            return false;

        checksum += simple_checksum((uint32_t)target_memory, readResult.value());
        file_read_index += readResult.value();
    }
    return true;
}

// Re-copies the bundled baseband after another image overwrote it in m4_code.
bool reload_bundled_baseband() {
    File app;
    if (app.open(external_app_path(bundled_app_name)))
        return false;
    if (!app.seek(bundled_offset))
        return false;
    uint32_t unused_checksum = 0;
    return copy_bundled_baseband(app, bundled_offset, unused_checksum);
}
}  // namespace

/* static */ std::vector<DynamicBitmap<16, 16>> ExternalItemsMenuLoader::bitmaps;

/* static */ void ExternalItemsMenuLoader::free_bitmaps() {
    std::vector<DynamicBitmap<16, 16>>().swap(bitmaps);
}

// iterates over all possible ext apps-s, and if it is runnable on the current system, it'll call the callback, and pass minimal info. used to print to console, and for autostart setting's app list. where the minimal info is enough
// please keep in sync with load_external_items
/* static */ void ExternalItemsMenuLoader::load_all_external_items_callback(std::function<void(AppInfoConsole&)> callback, bool module_included) {
    if (!callback) return;

    auto dev = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);

    if (dev && module_included) {
        auto device_info = dev->readDeviceInfo();

        if (device_info.has_value()) {
            for (uint32_t i = 0; i < device_info->application_count; i++) {
                auto appInfo = dev->getStandaloneAppInfo(i);
                if (appInfo.has_value() == false) {
                    continue;
                }

                if (appInfo->header_version > CURRENT_STANDALONE_APPLICATION_API_VERSION)
                    continue;

                AppInfoConsole appInfoConsole = {reinterpret_cast<char*>(&appInfo->app_name[0]), reinterpret_cast<char*>(&appInfo->app_name[0]), appInfo->menu_location};
                callback(appInfoConsole);
            }
        }
    }

    if (sd_card::status() != sd_card::Status::Mounted)
        return;

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        auto filePath = apps_dir / entry.path();
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        application_information_t application_information = {};

        auto readResult = app.read(&application_information, sizeof(application_information_t));
        if (!readResult)
            continue;

        if (application_information.header_version != CURRENT_HEADER_VERSION)
            continue;

        bool versionMatches = VERSION_MD5 == application_information.app_version;

        if (versionMatches) {
            std::string appshortname = filePath.filename().string();
            if (appshortname.size() >= 5 && appshortname.substr(appshortname.size() - 5) == ".ppma") {
                // Remove the ".ppma" suffix
                appshortname = appshortname.substr(0, appshortname.size() - 5);
            }
            AppInfoConsole appInfoConsole = {appshortname.c_str(), reinterpret_cast<char*>(&application_information.app_name[0]), application_information.menu_location};
            callback(appInfoConsole);
        }
    }

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppmp")) {
        auto filePath = apps_dir / entry.path();
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        standalone_application_information_t application_information = {};

        auto readResult = app.read(&application_information, sizeof(standalone_application_information_t));
        if (!readResult)
            continue;

        if (application_information.header_version > CURRENT_STANDALONE_APPLICATION_API_VERSION)
            continue;

        std::string appshortname = filePath.filename().string();
        if (appshortname.size() >= 5 && appshortname.substr(appshortname.size() - 5) == ".ppmp") {
            // Remove the ".ppmp" suffix
            appshortname = appshortname.substr(0, appshortname.size() - 5);
        }
        AppInfoConsole appInfoConsole = {appshortname.c_str(), reinterpret_cast<char*>(&application_information.app_name[0]), application_information.menu_location};
        callback(appInfoConsole);
    }
}

/* static */ std::vector<ExternalItemsMenuLoader::GridItemEx> ExternalItemsMenuLoader::load_external_items(app_location_t app_location, NavigationView& nav) {
    bitmaps.clear();

    std::vector<GridItemEx> external_apps;

    auto dev = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);

    if (dev) {
        auto device_info = dev->readDeviceInfo();

        if (device_info.has_value()) {
            for (uint32_t i = 0; i < device_info->application_count; i++) {
                auto appInfo = dev->getStandaloneAppInfo(i);
                if (appInfo.has_value() == false) {
                    continue;
                }

                if (appInfo->menu_location != app_location) {
                    continue;
                }

                if (appInfo->header_version > CURRENT_STANDALONE_APPLICATION_API_VERSION)
                    continue;

                GridItemEx gridItem = {};
                gridItem.text = reinterpret_cast<char*>(&appInfo->app_name[0]);

                gridItem.color = Color((uint16_t)appInfo->icon_color);

                auto dyn_bmp = DynamicBitmap<16, 16>{appInfo->bitmap_data};
                gridItem.bitmap = dyn_bmp.bitmap();
                bitmaps.push_back(std::move(dyn_bmp));

                gridItem.on_select = [&nav, appInfo, i]() {
                    auto dev2 = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);
                    if (dev2) {
                        const auto binary_size = appInfo->binary_size;
                        const size_t max_bundle_size =
                            portapack::memory::map::standalone_app.size() +
                            portapack::memory::map::m4_code.size() + 256U;
                        if (binary_size < sizeof(standalone_application_information_t) ||
                            binary_size > max_bundle_size) {
                            nav.display_modal("Error", "Unable to download app.");
                            return;
                        }

                        auto fetch_block = [&](size_t block_offset, std::vector<uint8_t>& out) -> bool {
                            for (uint8_t err = 0; err <= 5; ++err) {
                                out = dev2->downloadStandaloneApp(i, block_offset);
                                if (out.size() == 128U) {
                                    return true;
                                }
                            }
                            return false;
                        };

                        dev2->lockDevice();

                        // Detect optional 16-byte PPBB bundle trailer in the final 128-byte block.
                        bool has_bundle = false;
                        standalone_bundle_trailer_t trailer{};
                        if (appInfo->header_version >= 5U && binary_size >= 128U && (binary_size % 128U) == 0U) {
                            std::vector<uint8_t> last_block;
                            if (!fetch_block(binary_size - 128U, last_block)) {
                                nav.display_modal("Error", "Unable to download app.");
                                dev2->unlockDevice();
                                return;
                            }
                            memcpy(&trailer, last_block.data() + (128U - sizeof(trailer)), sizeof(trailer));
                            has_bundle = is_valid_bundle_trailer(trailer, binary_size);
                        }

                        const size_t app_size = has_bundle ? trailer.app_size : binary_size;
                        const bool high_load = (appInfo->header_version >= 5U);
                        const size_t aligned_size = high_load
                                                        ? ((app_size + 511U) & ~size_t{511U})
                                                        : app_size;
                        if (app_size > portapack::memory::map::standalone_app.size() ||
                            aligned_size > portapack::memory::map::standalone_app.size()) {
                            nav.display_modal("Error", "Unable to download app.");
                            dev2->unlockDevice();
                            return;
                        }

                        // Legacy apps (< v5) load at standalone_app.base() (0x10000000).
                        // v5+ apps load 512-byte aligned at the top of standalone_app so lower local_sram_0
                        // remains free for a standalone M4 baseband's RAM.
                        auto app_image = reinterpret_cast<uint8_t*>(
                            high_load
                                ? (portapack::memory::map::standalone_app.end() - aligned_size)
                                : portapack::memory::map::standalone_app.base());

                        std::vector<uint8_t> segment;
                        for (size_t j = 0; j < app_size; j += 128U) {
                            if (!fetch_block(j, segment)) {
                                nav.display_modal("Error", "Unable to download app.");
                                dev2->unlockDevice();
                                return;
                            }
                            const size_t copy_len = std::min<size_t>(segment.size(), app_size - j);
                            memcpy(app_image + j, segment.data(), copy_len);
                        }

                        if (has_bundle) {
                            // Stream embedded M4 baseband directly into m4_code (Bank 2) — zero Bank 1 overhead.
                            baseband::shutdown();
                            auto* m4_dst = reinterpret_cast<uint8_t*>(portapack::memory::map::m4_code.base());
                            size_t copied = 0;
                            while (copied < trailer.bb_size) {
                                const size_t src_off = trailer.bb_offset + copied;
                                const size_t blk_off = src_off & ~size_t{127U};
                                const size_t in_blk = src_off - blk_off;
                                if (!fetch_block(blk_off, segment)) {
                                    standalone_clear_bundled_baseband();
                                    nav.display_modal("Error", "Unable to download app.");
                                    dev2->unlockDevice();
                                    return;
                                }
                                const size_t chunk = std::min<size_t>(128U - in_blk, trailer.bb_size - copied);
                                memcpy(m4_dst + copied, segment.data() + in_blk, chunk);
                                copied += chunk;
                            }
                            standalone_set_bundled_baseband(trailer.bb_size);
                        } else {
                            standalone_clear_bundled_baseband();
                        }

                        nav.release_top_view();
                        if (!run_module_app(nav, app_image, app_size)) {
                            standalone_clear_bundled_baseband();
                            nav.display_modal("Error", "Unable to run downloaded app.");
                        }
                        dev2->unlockDevice();
                    } else
                        nav.display_modal("Error", "Unable to download app.");
                };

                gridItem.desired_position = -1;  // TODO: Where should we put the module's app icon? First? Last? Also configurable?

                external_apps.push_back(gridItem);
            }
        }
    }

    if (sd_card::status() != sd_card::Status::Mounted)
        return external_apps;

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppma")) {
        auto filePath = apps_dir / entry.path();
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        application_information_t application_information = {};

        auto readResult = app.read(&application_information, sizeof(application_information_t));
        if (!readResult)
            continue;

        if (application_information.menu_location != app_location)
            continue;

        if (application_information.header_version != CURRENT_HEADER_VERSION)
            continue;

        bool versionMatches = VERSION_MD5 == application_information.app_version;

        GridItemEx gridItem = {};
        gridItem.text = reinterpret_cast<char*>(&application_information.app_name[0]);

        if (versionMatches) {
            gridItem.color = Color((uint16_t)application_information.icon_color);

            auto dyn_bmp = DynamicBitmap<16, 16>{application_information.bitmap_data};
            gridItem.bitmap = dyn_bmp.bitmap();
            bitmaps.push_back(std::move(dyn_bmp));

            const auto filename = entry.path().stem();
            std::string app_name = filename.string();

            gridItem.on_select = [&nav, app_name]() {
                nav.release_top_view();
                if (!run_external_app(nav, app_name)) {
                    nav.display_modal("Error", "The .ppma file in your " + apps_dir.string() + "\nfolder can't be read. Please\nupdate your SD Card content.");
                }
            };

            gridItem.desired_position = application_information.desired_menu_position;
        } else {
            gridItem.color = Theme::getInstance()->fg_light->foreground;

            gridItem.bitmap = &bitmap_sd_card_error;

            gridItem.on_select = [&nav]() {
                nav.display_modal("Error", "The .ppma file in your " + apps_dir.string() + "\nfolder is outdated. Please\nupdate your SD Card content.");
            };

            gridItem.desired_position = application_information.desired_menu_position;
        }

        external_apps.push_back(gridItem);
    }

    for (const auto& entry : std::filesystem::directory_iterator(apps_dir, u"*.ppmp")) {
        auto filePath = apps_dir / entry.path();
        File app;

        auto openError = app.open(filePath);
        if (openError)
            continue;

        standalone_application_information_t application_information = {};

        auto readResult = app.read(&application_information, sizeof(standalone_application_information_t));
        if (!readResult)
            continue;

        if (application_information.menu_location != app_location)
            continue;

        if (application_information.header_version > CURRENT_STANDALONE_APPLICATION_API_VERSION)
            continue;

        GridItemEx gridItem = {};
        gridItem.text = reinterpret_cast<char*>(&application_information.app_name[0]);

        gridItem.color = Color((uint16_t)application_information.icon_color);

        auto dyn_bmp = DynamicBitmap<16, 16>{application_information.bitmap_data};
        gridItem.bitmap = dyn_bmp.bitmap();
        bitmaps.push_back(std::move(dyn_bmp));

        gridItem.on_select = [&nav, filePath]() {
            nav.release_top_view();
            if (!run_standalone_app(nav, filePath)) {
                nav.display_modal("Error", "The .ppmp file in your " + apps_dir.string() + "\nfolder can't be read. Please\nupdate your SD Card content.");
            }
        };

        gridItem.desired_position = -1;  // No desired position support for standalone apps yet

        external_apps.push_back(gridItem);
    }

    return external_apps;
}

/* static */ bool ExternalItemsMenuLoader::run_external_app(ui::NavigationView& nav, const std::string& app_name) {
    if (app_name.empty())
        return false;
    for (const unsigned char c : app_name) {
        if (c == 0 || c == '/' || c == '\\')
            return false;
    }

    File app;
    uint32_t checksum{0};

    auto openError = app.open(external_app_path(app_name));
    if (openError)
        return false;

    const size_t file_size = app.size();
    if (file_size < sizeof(application_information_t))
        return false;

    application_information_t application_information = {};

    auto readResult = app.read(&application_information, sizeof(application_information_t));
    if (!readResult || readResult.value() != sizeof(application_information_t))
        return false;

    const auto mem_loc = reinterpret_cast<uintptr_t>(application_information.memory_location);
    const auto m4_base = static_cast<uintptr_t>(portapack::memory::map::m4_code.base());
    const auto m4_end = static_cast<uintptr_t>(portapack::memory::map::m4_code.end());
    if (mem_loc < m4_base || mem_loc > m4_end)
        return false;

    const size_t app_part_size = (application_information.m4_app_offset != 0)
                                     ? application_information.m4_app_offset
                                     : file_size;
    if (app_part_size < sizeof(application_information_t) ||
        app_part_size > file_size ||
        app_part_size > (m4_end - mem_loc))
        return false;

    if (application_information.m4_app_offset != 0) {
        const size_t bundled_size = file_size - application_information.m4_app_offset;
        if (bundled_size == 0 || bundled_size > portapack::memory::map::m4_code.size())
            return false;
    }

    if (!app.seek(0))
        return false;

    if (application_information.m4_app_offset != 0) {
        // copy application image
        for (size_t file_read_index = 0; file_read_index < application_information.m4_app_offset;) {
            size_t bytes_to_read = std::filesystem::max_file_block_size;
            const size_t remaining = application_information.m4_app_offset - file_read_index;
            if (bytes_to_read > remaining)
                bytes_to_read = remaining;

            readResult = app.read(&application_information.memory_location[file_read_index], bytes_to_read);
            if (!readResult || readResult.value() != bytes_to_read)
                return false;

            checksum += simple_checksum((uint32_t)&application_information.memory_location[file_read_index], readResult.value());
            file_read_index += readResult.value();
        }

        // copy baseband image
        if (!copy_bundled_baseband(app, application_information.m4_app_offset, checksum))
            return false;
    } else {
        // copy application image
        for (size_t file_read_index = 0; file_read_index < file_size && file_read_index < portapack::memory::map::m4_code.size();) {
            size_t bytes_to_read = std::filesystem::max_file_block_size;
            const size_t remaining = file_size - file_read_index;
            if (bytes_to_read > remaining)
                bytes_to_read = remaining;

            readResult = app.read(&application_information.memory_location[file_read_index], bytes_to_read);
            if (!readResult || readResult.value() != bytes_to_read)
                return false;

            checksum += simple_checksum((uint32_t)&application_information.memory_location[file_read_index], readResult.value());
            file_read_index += readResult.value();
        }
    }

    if (checksum != EXT_APP_EXPECTED_CHECKSUM)
        return false;

    if (application_information.m4_app_offset != 0) {
        bundled_app_name = std::string{app_name};
        bundled_offset = application_information.m4_app_offset;
        m4_set_bundled_reloader(reload_bundled_baseband);
    } else {
        m4_set_bundled_reloader(nullptr);
        bundled_app_name = std::string{};
    }

    application_information.externalAppEntry(nav);
    return true;
}

/* static */ bool ExternalItemsMenuLoader::run_standalone_app(ui::NavigationView& nav, std::filesystem::path filePath) {
    File app;

    auto openError = app.open(filePath);
    if (openError)
        return false;

    const size_t total_size = app.size();
    const size_t max_bundle_size =
        portapack::memory::map::standalone_app.size() +
        portapack::memory::map::m4_code.size() + 256U;
    if (total_size < sizeof(standalone_application_information_t) ||
        total_size > max_bundle_size)
        return false;

    uint32_t header_version = 0;
    auto hdrRead = app.read(&header_version, sizeof(header_version));
    if (!hdrRead || hdrRead.value() != sizeof(header_version))
        return false;

    // Detect optional 16-byte PPBB bundle trailer at end of file.
    bool has_bundle = false;
    standalone_bundle_trailer_t trailer{};
    if (header_version >= 5U &&
        total_size >= sizeof(standalone_application_information_t) + sizeof(trailer)) {
        if (app.seek(total_size - sizeof(trailer))) {
            auto trRead = app.read(&trailer, sizeof(trailer));
            if (trRead && trRead.value() == sizeof(trailer)) {
                has_bundle = is_valid_bundle_trailer(trailer, total_size);
            }
        }
    }

    const size_t app_size = has_bundle ? trailer.app_size : total_size;
    if (app_size > portapack::memory::map::standalone_app.size())
        return false;

    // Legacy standalone apps (< v5, e.g. Pac-Man, DigitalRain, CW Studio) cannot
    // load a baseband and keep their exact historical base address (0x10000000).
    // v5+ apps load 512-byte aligned at the top of standalone_app so the lower
    // region of local_sram_0 remains free for a standalone M4 baseband's RAM.
    const bool high_load = (header_version >= 5U);
    const size_t aligned_size = high_load
                                    ? ((app_size + 511U) & ~size_t{511U})
                                    : app_size;
    if (aligned_size > portapack::memory::map::standalone_app.size())
        return false;

    auto app_image = reinterpret_cast<uint8_t*>(
        high_load
            ? (portapack::memory::map::standalone_app.end() - aligned_size)
            : portapack::memory::map::standalone_app.base());

    if (!app.seek(0))
        return false;

    // Read through an AHB SRAM bounce buffer so SDMMC IDMAC never DMAs directly
    // into Local SRAM or across Local SRAM sub-bank boundaries.
    alignas(4) uint8_t sector_buf[std::filesystem::max_file_block_size];
    for (size_t file_read_index = 0; file_read_index < app_size; file_read_index += std::filesystem::max_file_block_size) {
        const size_t bytes_to_read = std::min<size_t>(std::filesystem::max_file_block_size, app_size - file_read_index);
        auto readResult = app.read(sector_buf, bytes_to_read);
        if (!readResult || readResult.value() != bytes_to_read)
            return false;

        memcpy(&app_image[file_read_index], sector_buf, bytes_to_read);
    }

    relocate_standalone_app(app_image, app_size);

    if (has_bundle) {
        // Stream embedded M4 baseband directly into m4_code (Bank 2).
        baseband::shutdown();
        if (!app.seek(trailer.bb_offset)) {
            standalone_clear_bundled_baseband();
            return false;
        }
        auto* m4_dst = reinterpret_cast<uint8_t*>(portapack::memory::map::m4_code.base());
        for (size_t off = 0; off < trailer.bb_size; off += std::filesystem::max_file_block_size) {
            const size_t bytes_to_read = std::min<size_t>(std::filesystem::max_file_block_size, trailer.bb_size - off);
            auto readResult = app.read(sector_buf, bytes_to_read);
            if (!readResult || readResult.value() != bytes_to_read) {
                standalone_clear_bundled_baseband();
                return false;
            }
            memcpy(m4_dst + off, sector_buf, bytes_to_read);
        }
        standalone_set_bundled_baseband(trailer.bb_size);
    } else {
        standalone_clear_bundled_baseband();
    }

    m4_set_bundled_reloader(nullptr);
    nav.push<StandaloneView>(app_image);
    return true;
}

/* static */ bool ExternalItemsMenuLoader::run_module_app(ui::NavigationView& nav, uint8_t* app_image, size_t app_size) {
    if (!app_image ||
        app_size < sizeof(standalone_application_information_t) ||
        app_size > portapack::memory::map::standalone_app.size())
        return false;

    relocate_standalone_app(app_image, app_size);

    m4_set_bundled_reloader(nullptr);
    nav.push<StandaloneView>(app_image);
    return true;
}

}  // namespace ui
