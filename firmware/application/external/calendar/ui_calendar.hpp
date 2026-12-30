#ifndef __UI_CALENDAR_H__
#define __UI_CALENDAR_H__

#include "ui.hpp"
#include "ui_navigation.hpp"
#include "rtc_time.hpp"
#include "file.hpp"
#include <memory>

namespace ui::external_app::calendar {

class CalendarView : public View {
   public:
    explicit CalendarView(NavigationView& nav);
    std::string title() const override { return "Calendar"; }

   private:
    NavigationView& nav_;
    uint16_t year_{};
    uint8_t month_{}, day_{};
    std::vector<std::string> events_{};
    std::vector<std::string> selected_events_{};
    std::vector<std::unique_ptr<Button>> day_buttons_{};
    std::string event_input_buffer_{};

    Text date_text{{0, UI_POS_Y(0), screen_width, 16}, ""};
    Text month_title{{0, UI_POS_Y(1), screen_width, 16}, ""};
    Labels weekday_header{{{{9, UI_POS_Y(2)}, "SU", Theme::getInstance()->fg_light->foreground},
                           {{43, UI_POS_Y(2)}, "MO", Theme::getInstance()->fg_light->foreground},
                           {{77, UI_POS_Y(2)}, "TU", Theme::getInstance()->fg_light->foreground},
                           {{111, UI_POS_Y(2)}, "WE", Theme::getInstance()->fg_light->foreground},
                           {{145, UI_POS_Y(2)}, "TH", Theme::getInstance()->fg_light->foreground},
                           {{179, UI_POS_Y(2)}, "FR", Theme::getInstance()->fg_light->foreground},
                           {{213, UI_POS_Y(2)}, "SA", Theme::getInstance()->fg_light->foreground}}};
    Text event_heading{{0, UI_POS_Y(10), screen_width, 16}, "EVENTS"};
    Text events_text{{0, UI_POS_Y(11), screen_width, 16}, ""};
    Button previous_month{{UI_POS_X(0), UI_POS_Y(9), 40, 16}, "<"};
    Button next_month{{screen_width - 40, UI_POS_Y(9), 40, 16}, ">"};
    Button add_event{{UI_POS_X(0), UI_POS_Y_BOTTOM(3), 76, 28}, "+ EVENT"};
    Button set_today{{UI_POS_X(0) + 82, UI_POS_Y_BOTTOM(3), 76, 28}, "SET DATE"};
    Button delete_event{{UI_POS_X(0) + 164, UI_POS_Y_BOTTOM(3), 76, 28}, "DELETE"};

    static std::filesystem::path events_path();
    void load_events();
    bool save_events();
    void refresh();
    void change_month(int delta);
    void choose_day(uint8_t day);
    void add_event_for_day();
    std::string date_key() const;
    void focus() override;
};

}  // namespace ui::external_app::calendar
#endif
