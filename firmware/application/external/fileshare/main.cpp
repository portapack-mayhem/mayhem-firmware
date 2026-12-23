#include "ui.hpp"
#include "ui_file_share.hpp"
#include "ui_navigation.hpp"
#include "external_app.hpp"

namespace ui::external_app::fileshare {
void initialize_app(ui::NavigationView& nav) {
    nav.push<FileShareView>();
}
}  // namespace ui::external_app::fileshare

extern "C" {
__attribute__((section(".external_app.app_fileshare.application_information"), used)) application_information_t _application_information_fileshare = {
    (uint8_t*)0x00000000,
    ui::external_app::fileshare::initialize_app,
    CURRENT_HEADER_VERSION,
    VERSION_MD5,
    "File Share",
    {0x00, 0x00, 0xFE, 0x7F, 0x02, 0x40, 0xF2, 0x4F, 0x02, 0x40, 0xF2, 0x47, 0x02, 0x40, 0xFE, 0x7F,
     0x18, 0x00, 0x08, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    ui::Color::yellow().v,
    app_location_t::TRX,
    -1,
    {'P', 'C', 'H', 'T'},
    0x00000000};
}
