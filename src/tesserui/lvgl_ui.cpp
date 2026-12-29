// The LVGL renderer (docs/DESIGN.md section 10): construction, the loop, and
// the helpers its parts share (lvgl_internal.h).
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

std::string numberJson(const Item& item, double v) {
    char buf[40];
    if (item.type == NodeType::Integer) {
        snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(llround(v)));
        return buf;
    }
    snprintf(buf, sizeof(buf), "%.*f", item.precision >= 0 ? item.precision : 6, v);
    std::string s = buf;
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string text(JsonVariantConst v) {
    if (v.is<const char*>()) return v.as<const char*>();
    std::string out;
    serializeJson(v, out);
    return out;
}

bool isArc(const lv_obj_t* o) { return lv_obj_check_type(o, &lv_arc_class); }

int32_t positionOf(lv_obj_t* o) { return isArc(o) ? lv_arc_get_value(o) : lv_slider_get_value(o); }

void setPosition(lv_obj_t* o, int32_t v) {
    if (isArc(o)) {
        lv_arc_set_value(o, v);
    } else {
        lv_slider_set_value(o, v, LV_ANIM_OFF);
    }
}

double stepFor(const Item& i) {
    if (i.hasStep && i.step > 0) return i.step;
    if (i.type == NodeType::Integer) return 1;
    return i.precision >= 0 ? pow(10, -i.precision) : 1;
}

double clampTo(const Item& i, double v) {
    if (i.hasMin && v < i.min) v = i.min;
    if (i.hasMax && v > i.max) v = i.max;
    return v;
}

std::vector<std::string_view> segmentsOf(std::string_view path) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start <= path.size()) {
        size_t i = path.find('/', start);
        if (i == std::string_view::npos) i = path.size();
        if (i > start) out.push_back(path.substr(start, i - start));
        start = i + 1;
    }
    return out;
}

int32_t textWidth(const std::string& t, const lv_font_t* font) {
    lv_point_t size = {0, 0};
    lv_txt_get_size(&size, t.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

bool anyShown(const std::vector<Item>& items) {
    for (const Item& i : items) {
        if (!i.hidden) return true;
    }
    return false;
}

LvglUi::LvglUi(tesser::ApiClient& client, lv_display_t* display)
    : client_(client), display_(display), alive_(std::make_shared<int>(0)) {
    group_ = lv_group_create();
    std::weak_ptr<int> alive = alive_;
    client_.onNotification([this, alive](JsonObjectConst envelope) {
        if (alive.expired()) return;
        onNotification(envelope);
    });
}

LvglUi::~LvglUi() {
    alive_.reset();
    if (showPending_) lv_async_call_cancel(onShow, this);
    client_.onNotification(nullptr);
    unsubscribe();
    if (!eventsPath_.empty()) client_.unsubscribe(eventsPath_);
    if (retryTimer_) lv_timer_delete(retryTimer_);
    if (pollTimer_) lv_timer_delete(pollTimer_);
    if (menuTimer_) lv_timer_delete(menuTimer_);
    if (viewTimer_) lv_timer_delete(viewTimer_);
    endHolds();
    if (screen_) lv_obj_clean(screen_);
    if (toast_) lv_obj_delete(toast_);
    if (msgbox_) lv_msgbox_close(msgbox_);
    if (modal_) lv_group_delete(modal_);
    lv_group_delete(group_);
    if (styled_) {
        for (lv_style_t* st : {&rowStyle_, &columnStyle_, &listRowStyle_, &summaryStyle_, &growStyle_, &outlineStyle_}) {
            lv_style_reset(st);
        }
    }
}

void LvglUi::loop() {
    client_.process();
    uint32_t now = lv_tick_get();
    for (auto& b : bound_) {
        if (b->dirty && now - b->lastSent >= kThrottleMs) {
            b->dirty = false;
            std::string json = controlJson(*b);
            if (!json.empty() && json != b->sent) commit(*b, json);
        }
    }
    chartsMove(now);
    keepAlive(now);
    if (toast_ && toastUntil_ && static_cast<int32_t>(now - toastUntil_) >= 0) {
        lv_obj_set_hidden(toast_, true);
        toastUntil_ = 0;
    }
}

}  // namespace tesserui

#endif
