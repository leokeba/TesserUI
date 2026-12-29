// Shared by the LVGL renderer's source files (lvgl_*.cpp), not by
// applications: the controls bound to the page, and helpers.
#pragma once

#include "tesserui/lvgl_ui.h"

#if __has_include(<lvgl.h>)

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace tesserui {

using model::Item;
using model::ItemKind;
using model::NodeType;
using model::Widget;

constexpr uint32_t kThrottleMs = 100;  // sliders: one write per 100 ms while dragging (section 7.4)

// The free heap a page leaves: its values, notifications and the radio take
// from it after the last row is drawn.
constexpr size_t kBuildReserve = 20 * 1024;

std::string numberJson(const Item& item, double v);

// What a reply or a value reads as on screen: strings as they are.
std::string text(JsonVariantConst v);

// A slider's or a knob's (lv_arc) position: the two take the same writes.
bool isArc(const lv_obj_t* o);

int32_t positionOf(lv_obj_t* o);

void setPosition(lv_obj_t* o, int32_t v);

double stepFor(const Item& i);

double clampTo(const Item& i, double v);

std::vector<std::string_view> segmentsOf(std::string_view path);

bool anyShown(const std::vector<Item>& items);

// A list's row: what tapping it, or its switch, does.
struct LvglUi::RowRef {
    enum Kind : uint8_t { Open, Switch, Add, Page };
    LvglUi* ui = nullptr;
    size_t list = 0;  // the list's Bound
    Kind kind = Open;
    std::string id;    // the element's key or index
    std::string path;  // a switch's
    std::string title;
    lv_obj_t* field = nullptr;  // a keyed list's new key
    const Item* item = nullptr;  // a switch's
};

// A control bound to a path: a value's, an action's, or a link to open.
struct LvglUi::Bound {
    LvglUi* ui = nullptr;
    size_t index = 0;
    const Item* item = nullptr;  // null for menu entries
    Widget widget = Widget::Readout;
    bool section = false;    // a section's container, for its conditions
    bool forAction = false;  // the control is an action's argument, not a value
    lv_obj_t* row = nullptr;
    lv_obj_t* control = nullptr;
    lv_obj_t* value = nullptr;   // the value's text beside a slider or a bar, or a readout
    lv_obj_t* button = nullptr;  // an action's button
    lv_obj_t* result = nullptr;  // an action's reply
    lv_obj_t* minus = nullptr;
    lv_obj_t* plus = nullptr;
    lv_obj_t* unit = nullptr;  // a number field's unit, or its value's label (ui.labels)
    int pending = 0;
    uint32_t lastSent = 0;
    bool dirty = false;
    bool unsent = false;  // moved or typed, and its question (ui.confirm) not answered yet
    std::string sent;   // the last value written
    std::string shown;  // the value's JSON as last shown
    double scale = 1;
    std::vector<const char*> map;  // a button matrix's labels
    std::vector<std::string> mapText;
    std::string dropdownText;      // a value that isn't among the options
    lv_timer_t* hold = nullptr;
    lv_timer_t* release = nullptr;  // a hold's release, sent again
    int releases = 0;
    Widget fieldWidget = Widget::Readout;  // an action's argument input
    Route target;  // links and menu entries: where they go
    size_t draft = 0;        // a draft's field: the draft's index + 1
    bool edited = false;     // changed in its draft, not sent yet
    size_t draftApply = 0;   // a draft's apply or reset button
    size_t draftReset = 0;
    lv_chart_series_t* series = nullptr;
    uint32_t chartEvery = 0;  // a value's chart: milliseconds a point
    uint32_t chartMoved = 0;  // when its last point was started
    lv_obj_t* swatch = nullptr;   // a colour's
    lv_obj_t* needle = nullptr;   // a gauge's needle (an lv_line in its scale)
    lv_scale_section_t* fill = nullptr;  // and its dial, filled up to the value
    std::vector<std::unique_ptr<RowRef>> rows;  // a list's
    std::vector<model::Option> choices;  // a select's, with a keyed list's keys (ui.options)
    bool hasChoices = false;
    bool stalled = false;     // a keep-alive refused: not again until an edit
    bool keeping = false;     // one in flight
    uint32_t lastKeep = 0;
    lv_obj_t* zero = nullptr;  // a kept-alive number's way back to 0
    lv_obj_t* eye = nullptr;   // a secret field's: shows what is typed, hides it again
};

}  // namespace tesserui

#endif
