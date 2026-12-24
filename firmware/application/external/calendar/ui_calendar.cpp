#include "ui_calendar.hpp"
#include "ui_textentry.hpp"
#include "file_path.hpp"
#include "file_reader.hpp"
#include "string_format.hpp"
#include <algorithm>

namespace ui::external_app::calendar {
namespace {
const char* month_name(uint8_t month) {
    static constexpr const char* names[] = {"", "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
    return month >= 1 && month <= 12 ? names[month] : "UNKNOWN";
}
}  // namespace

std::filesystem::path CalendarView::events_path() {
    return settings_dir / u"CALENDAR.TXT";
}

CalendarView::CalendarView(NavigationView& nav)
    : nav_{nav} {
    const auto now = rtc_time::now();
    year_ = now.year();
    month_ = now.month();
    day_ = now.day();
    add_children({&month_title, &date_text, &weekday_header, &event_heading, &events_text,
                  &previous_month, &next_month, &add_event, &set_today, &delete_event});
    for (uint8_t index = 0; index < 42; ++index) {
        const uint8_t row = index / 7, column = index % 7;
        auto button = std::make_unique<Button>(Rect{column * 34, UI_POS_Y(3) + row * 16, 34, 16}, "");
        button->on_select = [this, index](Button&) {
            const auto first_weekday = rtc_time::day_of_week(year_, month_, 1);
            const int chosen = static_cast<int>(index) - first_weekday + 1;
            if (chosen > 0 && chosen <= rtc_time::days_per_month(year_, month_)) choose_day(static_cast<uint8_t>(chosen));
        };
        add_child(button.get());
        day_buttons_.push_back(std::move(button));
    }
    previous_month.on_select = [this](Button&) { change_month(-1); };
    next_month.on_select = [this](Button&) { change_month(1); };
    add_event.on_select = [this](Button&) { add_event_for_day(); };
    set_today.on_select = [this](Button&) {
        const auto now = rtc_time::now();
        auto selected_date = rtc::RTC(year_, month_, day_, now.hour(), now.minute(), now.second());
        rtc_time::set(selected_date);
        refresh();
    };
    delete_event.on_select = [this](Button&) {
        if (selected_events_.empty()) return;
        auto it = std::find(events_.begin(), events_.end(), date_key() + "|" + selected_events_.front());
        if (it != events_.end()) events_.erase(it);
        save_events();
        refresh();
    };
    load_events();
    refresh();
}

void CalendarView::focus() {
    add_event.focus();
}
std::string CalendarView::date_key() const {
    return to_string_dec_uint(year_, 4) + to_string_dec_uint(month_, 2) + to_string_dec_uint(day_, 2);
}

void CalendarView::load_events() {
    events_.clear();
    File file;
    if (file.open(events_path())) return;
    auto reader = FileLineReader(file);
    for (const auto& line : reader) {
        std::string item = line;
        while (!item.empty() && (item.back() == '\r' || item.back() == '\n')) item.pop_back();
        if (item.size() > 9 && item[8] == '|') events_.push_back(item);
    }
}

bool CalendarView::save_events() {
    ensure_directory(settings_dir);
    File file;
    if (file.open(events_path(), false, true)) return false;
    if (file.seek(0).is_error() || file.truncate().is_error()) return false;
    for (const auto& event : events_)
        if (file.write_line(event)) return false;
    return !file.sync();
}

void CalendarView::refresh() {
    month_title.set(std::string(month_name(month_)) + "  " + to_string_dec_uint(year_));
    const auto now = rtc_time::now();
    date_text.set("CURRENT DATE: " + to_string_dec_uint(now.day(), 2) + " / " + to_string_dec_uint(now.month(), 2) + " / " + to_string_dec_uint(now.year()));
    const uint8_t first_weekday = rtc_time::day_of_week(year_, month_, 1);
    const uint8_t month_days = rtc_time::days_per_month(year_, month_);
    for (uint8_t index = 0; index < day_buttons_.size(); ++index) {
        const int number = static_cast<int>(index) - first_weekday + 1;
        std::string label = " ";
        if (number > 0 && number <= month_days) {
            label = to_string_dec_uint(number);
            const auto key = to_string_dec_uint(year_, 4) + to_string_dec_uint(month_, 2) + to_string_dec_uint(number, 2);
            for (const auto& event : events_)
                if (event.compare(0, 8, key) == 0) {
                    label += "*";
                    break;
                }
            if (number == day_) label = "[" + label + "]";
        }
        day_buttons_[index]->set_focusable(number > 0 && number <= month_days);
        day_buttons_[index]->set_text(label);
    }
    selected_events_.clear();
    const auto key = date_key();
    for (const auto& event : events_)
        if (event.compare(0, 8, key) == 0) selected_events_.push_back(event.substr(9));
    if (selected_events_.empty()) {
        events_text.set("No events for this day");
    } else {
        std::string summary = selected_events_.front();
        if (selected_events_.size() > 1)
            summary += "  +" + to_string_dec_uint(selected_events_.size() - 1) + " more";
        events_text.set(summary);
    }
}

void CalendarView::choose_day(uint8_t day) {
    day_ = day;
    refresh();
}

void CalendarView::change_month(int delta) {
    int month = static_cast<int>(month_) + delta;
    if (month < 1) {
        month_ = 12;
        --year_;
    } else if (month > 12) {
        month_ = 1;
        ++year_;
    } else
        month_ = static_cast<uint8_t>(month);
    if (day_ > rtc_time::days_per_month(year_, month_)) day_ = rtc_time::days_per_month(year_, month_);
    refresh();
}

void CalendarView::add_event_for_day() {
    event_input_buffer_.clear();
    text_prompt(nav_, event_input_buffer_, 40, ENTER_KEYBOARD_MODE_ALPHA, [this](std::string& text) {
        if (text.empty()) return;
        events_.push_back(date_key() + "|" + text);
        if (!save_events()) nav_.display_modal("Calendar", "Could not save event to SD card");
        refresh();
    });
}

}  // namespace ui::external_app::calendar
