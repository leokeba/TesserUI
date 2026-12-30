// The LVGL renderer against real TesserAPI trees: taps on the host screen,
// checked against the device's values, and the device's changes, checked on
// screen (docs/DESIGN.md section 11).
//
//   ./tesserui_lcd_tests [filter]
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>
#include <vector>

#include "TesserAPI.h"
#include "check.h"
#include "lcd_host.h"
#include "tesserui/lvgl_ui.h"
#include "tesserui/views.h"
#include "trees.h"

namespace {

// A small node: one of each widget the renderer draws.
struct Node {
    tesser::Api api;
    tesser::EventNode* log = nullptr;  // /log: a log widget (ui.widget "log")
    bool on = false;
    bool ready = true;
    int level = 10;
    int basic = 1, deep = 7;
    double gain = 0.5;
    int count = 3;
    int mode = 0;  // an enum through a string
    char name[9] = "lamp";  // maxLength 8
    int presses = 0;
    int resets = 0;
    int turn = 20;
    double power = 10;
    int pin = -1;
    int dim = 0;
    char state[12] = "up";
    bool linked = false;
    double trim = 0.5;
    char key[17] = "";

    Node() {
        auto& lamp = api.object("lamp");
        lamp.value("on", on);
        lamp.value("ready", ready).readOnly();
        lamp.value("level", level).range(0, 100).unit("%");
        lamp.value("gain", gain).range(0, 1).step(0.05);
        lamp.value("count", count);
        lamp.value("name", name);
        lamp.action("press", [this] { presses++; });
        lamp.action("reset", [this] { resets++; }).ui("confirm", "Reset the lamp?");
        auto& more = api.object("more");
        more.value("count", count);
        auto& dials = api.object("dials");
        dials.value("turn", turn).range(0, 100).ui("widget", "knob");
        dials.value("power", power).range(0, 50).unit("W").ui("widget", "gauge");
        dials.value("pin", pin).range(-1, 48).ui("widget", "number").ui("labels", "-1=none");
        dials.value("dim", dim).range(0, 10).ui("labels", "0=off");
        dials.value("trim", trim).range(-1, 1).step(0.01);
        dials.value("key", key).secret();
        auto& fold = api.object("fold");
        fold.value("basic", basic).label("Basic");
        fold.value("second", basic).label("Second");
        fold.value("deep", deep).label("Deep").readOnly().ui("advanced");
        fold.value("gated", deep).label("Gated").readOnly().ui("advanced").ui("visibleWhen", "/lamp/on=true");
        // An index (section 6.3): its sub-entries are rows, with summaries.
        auto& sys = api.object("sys").ui("page");
        auto& net = sys.object("net").label("Network").ui("summary", "status/state");
        net.object("status").value("state", state);
        auto& peer = sys.object("peer").label("Peer").ui("summary", "linked");
        peer.value("linked", linked);
        log = &sys.event("log").label("Log").ui("widget", "log").ui("lines", 3);
    }
};

struct Rig {
    Node node;
    tesser::LocalClient client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());  // coalesced notifications go out here, on the screen's clock
        ui.loop();
    };

    Rig() {
        ui.begin("/");
        screen.run(200, each);
    }
    void open(const char* path) {
        ui.open(path);
        screen.run(300, each);
    }
    // The value shown on the label's own row (a readout, or a slider's).
    std::string text(const char* labelText) {
        lv_obj_t* l = screen.label(labelText);
        if (!l) return "(no label)";
        lv_obj_t* row = lv_obj_get_parent(l);
        lv_obj_t* v = lv_obj_get_child(row, static_cast<int32_t>(lv_obj_get_child_count(row)) - 1);
        if (v == l || !lv_obj_check_type(v, &lv_label_class)) return "(no value)";
        return lv_label_get_text(v);
    }
    // A value changed by the device, as another client would.
    void deviceSet(const char* path, const char* json) {
        tesser::LocalClient other(node.api);
        other.set(path, json);
        other.process();
        screen.run(300, each);
    }
};

}  // namespace

TEST(lcd_menu_lists_entries) {
    Rig r;
    CHECK(r.ui.current().empty());
    CHECK(r.screen.label("Lamp") != nullptr);
    CHECK(r.screen.label("More") != nullptr);
    r.screen.tap(r.screen.label("Lamp"), r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.ui.current(), "/lamp");
    CHECK(r.screen.label("Level") != nullptr);
    r.ui.back();
    r.screen.run(100, r.each);
    CHECK(r.ui.current().empty());
}

// Advanced settings are built when they are opened, with their values.
TEST(lcd_advanced_built_when_opened) {
    Rig r;
    r.open("/fold");
    CHECK(r.screen.label("Basic") != nullptr);
    // No object of theirs, hidden or not.
    lv_obj_t* heading = r.screen.label(LV_SYMBOL_RIGHT " Advanced");
    CHECK(heading != nullptr);
    if (!heading) return;
    lv_obj_t* row = lv_obj_get_parent(heading);
    CHECK_EQ(lv_obj_get_child_count(lv_obj_get_sibling(row, 1)), 0u);
    lv_obj_t* head = r.screen.label(LV_SYMBOL_RIGHT " Advanced");
    CHECK(head != nullptr);
    if (!head) return;
    r.screen.tap(head, r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.text("Deep"), "7");
    r.node.deep = 8;
    r.node.api.changed("/fold/deep");
    r.screen.run(300, r.each);
    CHECK_EQ(r.text("Deep"), "8");
    // Shown by a value of another page.
    CHECK(r.screen.label("Gated") == nullptr);
    r.deviceSet("/lamp/on", "true");
    CHECK(r.screen.label("Gated") != nullptr);
    r.ui.back();
    r.screen.run(100, r.each);
}

// With the heap nearly gone, a page stops and says so.
TEST(lcd_page_stops_before_the_heap_is_gone) {
    Rig r;
    static lcd::Screen* screen;
    screen = &r.screen;
    tesser::setFreeHeapProbe([] { return screen->label("Basic") ? size_t(15000) : size_t(100000); });
    r.open("/fold");
    CHECK(r.screen.label("Basic") != nullptr);
    CHECK(r.screen.label("Second") == nullptr);
    CHECK(r.screen.label("No memory for the rest: open it on the web") != nullptr);
    tesser::setFreeHeapProbe(nullptr);
    r.open("/lamp");
    r.open("/fold");
    CHECK(r.screen.label("Second") != nullptr);
    CHECK(r.screen.label("No memory for the rest: open it on the web") == nullptr);
}

TEST(lcd_toggle_writes) {
    Rig r;
    r.open("/lamp");
    lv_obj_t* sw = r.screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    r.screen.tap(sw, r.each);
    CHECK(r.node.on);
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));
    r.screen.tap(sw, r.each);
    CHECK(!r.node.on);
}

TEST(lcd_follows_the_device) {
    Rig r;
    r.open("/lamp");
    CHECK_EQ(r.text("Level"), "10 %");
    r.deviceSet("/lamp/level", "42");
    CHECK_EQ(r.text("Level"), "42 %");
    r.deviceSet("/lamp/on", "true");
    CHECK(lv_obj_has_state(r.screen.control("On"), LV_STATE_CHECKED));
    lv_obj_t* led = r.screen.control("Ready");
    // A plain circle, green while on (DESIGN §10.3: `led` is an indicator).
    CHECK(led && lv_color_eq(lv_obj_get_style_bg_color(led, LV_PART_MAIN), lv_palette_main(LV_PALETTE_GREEN)));
    CHECK(led && lv_obj_get_style_shadow_width(led, LV_PART_MAIN) > 0);
}

TEST(lcd_slider_writes_where_it_is_tapped) {
    Rig r;
    r.open("/lamp");
    lv_obj_t* slider = nullptr;
    // The level's slider is the second line of its row.
    lv_obj_t* l = r.screen.label("Level");
    if (l) slider = lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1);
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (!slider) return;
    r.screen.tap(slider, r.each, 0.75f, 0.5f);
    r.screen.run(300, r.each);
    CHECK(r.node.level > 60 && r.node.level < 90);
    CHECK_EQ(r.text("Level"), std::to_string(r.node.level) + " %");
}

// A knob is an lv_arc with its value in the middle.
TEST(lcd_knob_turns) {
    Rig r;
    r.open("/dials");
    lv_obj_t* knob = r.screen.control("Turn");
    CHECK(knob && lv_obj_check_type(knob, &lv_arc_class));
    if (!knob) return;
    lv_obj_t* value = lv_obj_get_child(knob, 0);
    CHECK_EQ(std::string(lv_label_get_text(value)), "20");
    // Dragged to its right (0 degrees, 225 of its 270): about 83.
    lv_area_t a;
    lv_obj_get_coords(knob, &a);
    r.screen.press(a.x2 - 3, (a.y1 + a.y2) / 2);
    r.screen.run(600, r.each);
    r.screen.release();
    r.screen.run(300, r.each);
    CHECK(r.node.turn > 75 && r.node.turn < 90);
    CHECK_EQ(std::string(lv_label_get_text(value)), std::to_string(r.node.turn));
    r.deviceSet("/dials/turn", "40");
    CHECK_EQ(lv_arc_get_value(knob), 40);
    CHECK_EQ(std::string(lv_label_get_text(value)), "40");
}

// A gauge: an lv_scale's needle, and the value under it.
TEST(lcd_gauge_follows_the_device) {
    Rig r;
    r.open("/dials");
    lv_obj_t* box = r.screen.control("Power");
    lv_obj_t* scale = box ? lv_obj_get_child(lv_obj_get_child(box, 0), 0) : nullptr;
    CHECK(scale && lv_obj_check_type(scale, &lv_scale_class));
    if (!scale) return;
    lv_obj_t* value = lv_obj_get_child(box, 1);
    lv_obj_t* needle = lv_obj_get_child(scale, 0);
    CHECK_EQ(std::string(lv_label_get_text(value)), "10 W");
    // At a fifth of its range, the needle points up and left of the centre.
    int32_t centre = lv_obj_get_style_width(scale, LV_PART_MAIN) / 2;
    const lv_point_precise_t* p = lv_line_get_points(needle);
    CHECK(p && p[1].x < centre && p[1].y < centre);
    r.deviceSet("/dials/power", "45");
    CHECK_EQ(std::string(lv_label_get_text(value)), "45 W");
    p = lv_line_get_points(needle);
    CHECK(p && p[1].x > centre && p[1].y < centre);
}

// ui.labels on numbers: beside a number field, in place of a slider's value.
TEST(lcd_number_labels) {
    Rig r;
    r.open("/dials");
    lv_obj_t* box = r.screen.control("Pin");
    CHECK(box && lv_obj_get_child_count(box) == 4);
    if (!box || lv_obj_get_child_count(box) != 4) return;
    lv_obj_t* field = lv_obj_get_child(box, 1);
    lv_obj_t* unit = lv_obj_get_child(box, 2);
    CHECK_EQ(std::string(lv_textarea_get_text(field)), "-1");
    CHECK_EQ(std::string(lv_label_get_text(unit)), "none");
    r.screen.tap(lv_obj_get_child(box, 3), r.each);  // +
    CHECK_EQ(r.node.pin, 0);
    CHECK_EQ(std::string(lv_label_get_text(unit)), "");
    r.deviceSet("/dials/pin", "-1");
    CHECK_EQ(std::string(lv_label_get_text(unit)), "none");
    CHECK_EQ(r.text("Dim"), "off");
    r.deviceSet("/dials/dim", "3");
    CHECK_EQ(r.text("Dim"), "3");
}

// ui.summary: the row that opens an object shows a value of it.
TEST(lcd_link_summaries) {
    Rig r;
    r.open("/sys");
    CHECK(r.screen.label("up") != nullptr);
    CHECK(r.screen.label("Off") != nullptr);
    r.deviceSet("/sys/net/status/state", "\"down\"");
    CHECK(r.screen.label("down") != nullptr);
    r.deviceSet("/sys/peer/linked", "true");
    CHECK(r.screen.label("On") != nullptr);
    // Tapping the row, summary included, opens it.
    r.screen.tap(r.screen.label("down"), r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.ui.current(), "/sys/net");
}

// A range spanning 0 dragged near it gives exactly 0 (section 5.1).
TEST(lcd_slider_detent_at_zero) {
    Rig r;
    r.open("/dials");
    lv_obj_t* slider = r.screen.control("Trim");
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (!slider) return;
    r.screen.tap(slider, r.each, 0.515f, 0.5f);  // about +0.03: within 2.5 % of 2
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.trim, 0.0);
    CHECK_EQ(lv_slider_get_value(slider), 0);
    r.screen.tap(slider, r.each, 0.75f, 0.5f);  // far from it: not snapped
    r.screen.run(300, r.each);
    CHECK(r.node.trim > 0.4 && r.node.trim < 0.6);
}

// A secret field's eye shows what is typed; sending hides it again.
TEST(lcd_secret_eye) {
    Rig r;
    r.open("/dials");
    lv_obj_t* field = r.screen.control("Key");
    lv_obj_t* l = r.screen.label("Key");
    lv_obj_t* eye = l ? lv_obj_get_child(lv_obj_get_parent(l), -1) : nullptr;
    CHECK(field && lv_obj_check_type(field, &lv_textarea_class) && eye && lv_obj_check_type(eye, &lv_button_class));
    if (!field || !eye) return;
    CHECK(lv_textarea_get_password_mode(field));
    r.screen.tap(eye, r.each);
    CHECK(!lv_textarea_get_password_mode(field));
    r.screen.tap(field, r.each);
    lv_textarea_set_text(field, "abc");
    lv_obj_send_event(field, LV_EVENT_READY, nullptr);
    r.screen.run(300, r.each);
    CHECK_EQ(std::string(r.node.key), "abc");
    CHECK_EQ(std::string(lv_textarea_get_text(field)), "");
    CHECK(lv_textarea_get_password_mode(field));
}

TEST(lcd_number_steps) {
    Rig r;
    r.open("/lamp");
    lv_obj_t* ta = nullptr;
    lv_obj_t* l = r.screen.label("Count");
    if (l) ta = lv_obj_get_child(lv_obj_get_child(lv_obj_get_parent(l), 1), 1);
    CHECK(ta && lv_obj_check_type(ta, &lv_textarea_class));
    if (!ta) return;
    CHECK_EQ(std::string(lv_textarea_get_text(ta)), "3");
    lv_obj_t* plus = lv_obj_get_child(lv_obj_get_parent(ta), -1);
    r.screen.tap(plus, r.each);
    r.screen.tap(plus, r.each);
    CHECK_EQ(r.node.count, 5);
    CHECK_EQ(std::string(lv_textarea_get_text(ta)), "5");
}

TEST(lcd_turns_to_portrait) {
    Rig r;
    r.open("/lamp");
    r.screen.resize(240, 320);
    r.screen.run(100, r.each);
    lv_obj_t* sw = r.screen.control("On");
    CHECK(sw != nullptr);
    if (!sw) return;
    lv_area_t a;
    lv_obj_get_coords(sw, &a);
    CHECK(a.x2 < 240);  // laid out again at the new width
    r.screen.tap(sw, r.each);
    CHECK(r.node.on);
}

TEST(lcd_button_calls) {
    Rig r;
    r.open("/lamp");
    r.screen.tap(r.screen.label("Press"), r.each);
    CHECK_EQ(r.node.presses, 1);
}

TEST(lcd_confirm_asks_first) {
    Rig r;
    r.open("/lamp");
    r.screen.tap(r.screen.label("Reset"), r.each);
    CHECK_EQ(r.node.resets, 0);
    CHECK(r.screen.label("Reset the lamp?") != nullptr);
    r.screen.tap(r.screen.label("Cancel"), r.each);
    CHECK_EQ(r.node.resets, 0);
    CHECK(r.screen.label("Reset the lamp?") == nullptr);
    r.screen.tap(r.screen.label("Reset"), r.each);
    r.screen.tap(r.screen.label("OK"), r.each);
    CHECK_EQ(r.node.resets, 1);
}

TEST(lcd_text_through_the_keyboard) {
    Rig r;
    r.open("/lamp");
    lv_obj_t* ta = r.screen.control("Name");
    CHECK(ta && lv_obj_check_type(ta, &lv_textarea_class));
    if (!ta) return;
    CHECK_EQ(std::string(lv_textarea_get_text(ta)), "lamp");
    r.screen.tap(ta, r.each);
    // The keyboard edits the field; its check key is READY.
    lv_textarea_set_text(ta, "porch");
    lv_obj_send_event(ta, LV_EVENT_READY, nullptr);
    r.screen.run(200, r.each);
    CHECK_EQ(std::string(r.node.name), "porch");
}

TEST(lcd_refused_write_restores) {
    Rig r;
    r.open("/lamp");
    lv_obj_t* ta = r.screen.control("Name");
    if (!ta) return;
    r.screen.tap(ta, r.each);
    lv_textarea_set_max_length(ta, 0);  // let it past the field's own limit
    lv_textarea_set_text(ta, "far too long");
    lv_obj_send_event(ta, LV_EVENT_READY, nullptr);
    r.screen.run(200, r.each);
    CHECK_EQ(std::string(r.node.name), "lamp");
    CHECK_EQ(std::string(lv_textarea_get_text(ta)), "lamp");
}

// ---- More widgets: forms, arguments, lists, flags, colours, toasts --------

namespace {

struct Spot {
    std::string name = "here";
    int x = 0;
};
void describe(tesser::Object& o, Spot& s) {
    o.value("name", s.name);
    o.value("x", s.x).range(0, 10);
}

struct Source {
    std::string name;
    double az = 0;
    bool on = false;
};
void describe(tesser::Object& o, Source& s) {
    o.value("name", s.name);
    o.value("az", s.az).range(0, 360);
    o.value("on", s.on);
}

struct Slot {
    int hour = 0;
    bool enabled = false;
    int runs = 0;
};
void describe(tesser::Object& o, Slot& s) {
    o.value("hour", s.hour).range(0, 23);
    o.value("enabled", s.enabled);
    o.value("runs", s.runs).readOnly();
}

enum class FixtureMode { Off, Auto };
struct Fixture {
    std::string name;
    FixtureMode mode = FixtureMode::Off;
    int level = 0;
    int days = 0;
    bool on = false;
};
void describe(tesser::Object& o, Fixture& f) {
    o.value("name", f.name);
    o.value("mode", f.mode, {"off", "auto"}).ui("labels", "Off,Auto");
    o.value("level", f.level).range(0, 9);
    o.value("days", f.days).ui("widget", "flags").ui("labels", "Mo,Tu,We");
    o.value("on", f.on);
}

struct Rich {
    tesser::Api api;
    double az = 10, el = 20;
    int goes = 0;
    std::vector<Spot> spots;
    std::vector<Source> sources{{"Sun", 120, true}, {"Moon", 200, false}};
    std::vector<Slot> slots{{7, true, 3}, {19, false, 0}, {22, true, 1}};
    std::vector<int> gains{10, 40};
    std::vector<Fixture> fixtures{{"Hall", FixtureMode::Auto, 4, 0x05, true}};
    int days = 0x05;
    std::string color = "#102030";
    tesser::EventNode* alarm = nullptr;

    Rich() {
        auto& t = api.object("target").label("Target").ui("form");
        t.value("az", az).range(0, 360);
        t.value("el", el).range(0, 90);
        t.action("go", [this] { goes++; }).label("Go");
        auto& m = api.object("misc").label("Misc");
        m.action("add", [this](const Spot& s) { spots.push_back(s); }).label("Add spot");
        m.value("days", days).ui("widget", "flags").ui("labels", "Mon,Tue,Wed");
        m.value("color", color).ui("widget", "color");
        alarm = &m.event("alarm").label("Alarm").ui("toast", "warn");
        auto& l = api.object("lists").label("Lists");
        l.list("sources", sources).maxSize(4).key("name");
        l.list("slots", slots).maxSize(4);
        l.array("gains", gains).range(0, 100).maxSize(4);
        l.list("fixtures", fixtures).key("name");
    }
};

struct RichRig {
    Rich node;
    tesser::LocalClient client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    RichRig() {
        ui.begin("/");
        screen.run(200, each);
    }
    void open(const char* path) {
        ui.open(path);
        screen.run(300, each);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (!l) printf("  no label \"%s\"\n", text);
        if (l) screen.tap(l, each);
        screen.run(300, each);
    }
    // Types into a field as the keyboard would, then its check key.
    void type(lv_obj_t* ta, const char* text) {
        screen.tap(ta, each);
        lv_textarea_set_text(ta, text);
        lv_obj_send_event(ta, LV_EVENT_READY, nullptr);
        screen.run(300, each);
    }
};

lv_obj_t* textareaOf(lv_obj_t* c) {
    if (!c) return nullptr;
    if (lv_obj_check_type(c, &lv_textarea_class)) return c;
    uint32_t n = lv_obj_get_child_count(c);
    for (uint32_t i = 0; i < n; i++) {
        if (lv_obj_t* t = textareaOf(lv_obj_get_child(c, static_cast<int32_t>(i)))) return t;
    }
    return nullptr;
}

}  // namespace

TEST(lcd_form_sends_one_patch) {
    RichRig r;
    r.open("/target");
    lv_obj_t* az = textareaOf(r.screen.control("Az"));
    // Az has a range: a slider. Edit it through its slider instead.
    lv_obj_t* l = r.screen.label("Az");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    (void)az;
    if (!slider) return;
    r.screen.tap(slider, r.each, 0.5f, 0.5f);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.az, 10.0);  // a draft: nothing sent yet
    CHECK_EQ(r.node.goes, 0);
    r.tap("Go");
    CHECK(r.node.az > 150 && r.node.az < 210);
    CHECK_EQ(r.node.el, 20.0);  // untouched: left out
    CHECK_EQ(r.node.goes, 1);
}

TEST(lcd_form_reset_discards) {
    RichRig r;
    r.open("/target");
    lv_obj_t* l = r.screen.label("El");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    if (!slider) {
        CHECK(slider != nullptr);
        return;
    }
    r.screen.tap(slider, r.each, 0.9f, 0.5f);
    r.screen.run(200, r.each);
    r.tap("Reset");
    CHECK_EQ(lv_slider_get_value(slider), 2000);  // el in hundredths: the device's value again
    r.tap("Go");
    CHECK_EQ(r.node.el, 20.0);
    CHECK_EQ(r.node.goes, 1);
}

TEST(lcd_object_argument) {
    RichRig r;
    r.open("/misc");
    lv_obj_t* name = r.screen.control("Name");
    CHECK(name && lv_obj_check_type(name, &lv_textarea_class));
    if (!name) return;
    r.type(name, "there");
    r.tap("Add spot");
    CHECK_EQ(r.node.spots.size(), static_cast<size_t>(1));
    if (r.node.spots.empty()) return;
    CHECK_EQ(r.node.spots[0].name, "there");
    CHECK_EQ(r.node.spots[0].x, 0);  // untouched: the device's default
}

TEST(lcd_flags_and_color) {
    RichRig r;
    r.open("/misc");
    lv_obj_t* flags = r.screen.control("Days");
    CHECK(flags && lv_obj_get_child_count(flags) == 3);
    if (!flags) return;
    CHECK(lv_obj_has_state(lv_obj_get_child(flags, 0), LV_STATE_CHECKED));
    CHECK(!lv_obj_has_state(lv_obj_get_child(flags, 1), LV_STATE_CHECKED));
    r.screen.tap(lv_obj_get_child(flags, 1), r.each);
    CHECK_EQ(r.node.days, 0x07);
    r.node.color = "#ff0000";
    r.node.api.changed("/misc/color");
    r.screen.run(300, r.each);
    // The colour's three sliders, under its swatch.
    lv_obj_t* rLabel = r.screen.label("R");
    lv_obj_t* rgb = rLabel ? lv_obj_get_parent(lv_obj_get_parent(rLabel)) : nullptr;
    CHECK(rgb != nullptr);
    if (!rgb) return;
    lv_obj_t* red = lv_obj_get_child(lv_obj_get_child(rgb, 0), 1);
    CHECK_EQ(lv_slider_get_value(red), 255);
    lv_obj_t* blue = lv_obj_get_child(lv_obj_get_child(rgb, 2), 1);
    r.screen.tap(blue, r.each, 0.999f, 0.5f);
    r.screen.run(300, r.each);
    // Blue near its top (a tap's precision), red and green kept.
    CHECK_EQ(r.node.color.substr(0, 5), "#ff00");
    CHECK(strtol(r.node.color.c_str() + 5, nullptr, 16) > 0xf0);
}

// A list's line: its name, then up to three short values (section 4).
TEST(lcd_list_line_values) {
    RichRig r;
    r.open("/lists");
    lv_obj_t* hall = r.screen.label("Hall");
    CHECK(hall != nullptr);
    if (!hall) return;
    lv_obj_t* values = lv_obj_get_child(lv_obj_get_parent(hall), 1);
    CHECK(values && lv_obj_check_type(values, &lv_label_class));
    if (values) CHECK_EQ(std::string(lv_label_get_text(values)), "Auto \xE2\x80\xA2 4 \xE2\x80\xA2 Mo We");
}

TEST(lcd_event_toasts) {
    RichRig r;
    r.open("/lists");  // anywhere in the node
    r.node.alarm->emit(std::string("door open"));
    r.screen.run(300, r.each);
    CHECK(r.screen.label("Alarm: door open") != nullptr);
}

TEST(lcd_keyed_list) {
    RichRig r;
    r.open("/lists");
    CHECK(r.screen.label("Sun") != nullptr);
    CHECK(r.screen.label("Moon") != nullptr);
    // Its switch: the first writable boolean, written in place.
    lv_obj_t* sun = r.screen.label("Sun");
    lv_obj_t* sw = sun ? lv_obj_get_child(lv_obj_get_parent(sun), 2) : nullptr;
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (sw) r.screen.tap(sw, r.each);
    r.screen.run(300, r.each);
    CHECK(!r.node.sources[0].on);
    // Added by key.
    lv_obj_t* field = nullptr;
    for (lv_obj_t* o = r.screen.label("Moon"); o; o = nullptr) {
        lv_obj_t* rows = lv_obj_get_parent(lv_obj_get_parent(o));
        field = textareaOf(lv_obj_get_child(rows, -1));
    }
    CHECK(field != nullptr);
    if (field) r.type(field, "Star");
    CHECK_EQ(r.node.sources.size(), static_cast<size_t>(3));
    if (r.node.sources.size() == 3) {
        CHECK_EQ(r.node.sources[2].name, "Star");
        CHECK_EQ(r.node.sources[0].az, 120.0);  // the others kept whole
    }
    // An element's page: its fields, written through it by key.
    r.tap("Moon");
    CHECK_EQ(r.ui.current(), "/lists/sources/Moon");
    lv_obj_t* name = r.screen.control("Name");
    CHECK(name && lv_obj_check_type(name, &lv_textarea_class));
    if (name) CHECK_EQ(std::string(lv_textarea_get_text(name)), "Moon");
    // Removed from its page.
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(r.node.sources.size(), static_cast<size_t>(2));
    if (r.node.sources.size() == 2) CHECK_EQ(r.node.sources[1].name, "Star");
    CHECK_EQ(r.ui.current(), "/lists");
}

TEST(lcd_indexed_list) {
    RichRig r;
    r.open("/lists");
    r.tap("19");  // no key: by index, named by its first field (hour)
    CHECK_EQ(r.ui.current(), "/lists/slots/1");
    lv_obj_t* runs = r.screen.label("Runs");
    CHECK(runs != nullptr);  // a read-only field: a readout
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(r.node.slots.size(), static_cast<size_t>(2));
    if (r.node.slots.size() == 2) {
        CHECK_EQ(r.node.slots[0].hour, 7);
        CHECK_EQ(r.node.slots[1].hour, 22);  // moved down, its fields written
    }
}

namespace {

struct Account {
    std::string name;
    std::string password;
};
void describe(tesser::Object& o, Account& a) {
    o.value("name", a.name);
    o.value("password", a.password).secret();
}

// An indexed (not keyed) list of accounts, each with a secret password.
struct Accounts {
    tesser::Api api;
    std::vector<Account> accounts{{"Alice", "pw-alice"}, {"Bob", "pw-bob"}, {"Carol", "pw-carol"}};
    Accounts() { api.list("accounts", accounts).maxSize(4); }
};

// A LocalClient that keeps the body of every Set, so a case can check what
// a write actually said, not only what the node ended up holding.
struct SetRecorder : tesser::LocalClient {
    using LocalClient::LocalClient;
    std::vector<std::pair<std::string, std::string>> sets;  // path, body
    bool request(tesser::Op op, std::string_view path, std::string_view body, ResponseHandler done,
                 const tesser::Query& query) override {
        if (op == tesser::Op::Set) sets.emplace_back(std::string(path), std::string(body));
        return LocalClient::request(op, path, body, std::move(done), query);
    }
};

}  // namespace

// An account whose secret sits inside a nested object.
struct NestedAccount {
    std::string name;
    std::string token;
};
void describe(tesser::Object& o, NestedAccount& a) {
    o.value("name", a.name);
    o.object("cred").value("token", a.token).secret();
}

// Drives a node's /accounts, a list of three.
struct AccountsRig {
    tesser::Api& api;
    SetRecorder client{api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        api.poll(lv_tick_get());
        ui.loop();
    };
    explicit AccountsRig(tesser::Api& a) : api(a) {
        ui.begin("/");
        screen.run(200, each);
        open("Alice");
    }
    void open(const char* row) {
        ui.open("/accounts");
        screen.run(300, each);
        tap(row);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (l) screen.tap(l, each);
        screen.run(300, each);
    }
    bool wrote() const {
        for (const auto& s : client.sets)
            if (s.first == "/accounts") return true;
        return false;
    }
};

// An indexed list's rows are patched by index, and a secret can't be read:
// removing Alice would give Bob her password. Only the last one can go.
TEST(lcd_indexed_list_with_secrets_removes_its_last) {
    Accounts node;
    AccountsRig r(node.api);
    CHECK_EQ(r.ui.current(), std::string("/accounts/0"));
    CHECK(r.screen.label("Only the last one can be removed") != nullptr);
    r.tap(LV_SYMBOL_TRASH " Remove");
    CHECK(r.screen.label("OK") == nullptr);
    CHECK(!r.wrote());
    CHECK_EQ(node.accounts.size(), static_cast<size_t>(3));
    r.open("Carol");
    CHECK(r.screen.label("Only the last one can be removed") == nullptr);
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(node.accounts.size(), static_cast<size_t>(2));
    if (node.accounts.size() != 2) return;
    CHECK_EQ(node.accounts[0].name + node.accounts[0].password, "Alicepw-alice");
    CHECK_EQ(node.accounts[1].name + node.accounts[1].password, "Bobpw-bob");
}

// The confirmation was up when another client added an element: the one shown
// isn't the last any more.
TEST(lcd_indexed_list_with_secrets_grown_while_asked) {
    Accounts node;
    AccountsRig r(node.api);
    r.open("Carol");
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.client.request(tesser::Op::Set, "/accounts", "[{},{},{},{\"name\":\"Dave\"}]", [](tesser::Status, JsonVariantConst) {}, {});
    r.client.sets.clear();
    r.screen.run(400, r.each);
    r.tap("OK");
    CHECK(!r.wrote());
    CHECK_EQ(node.accounts.size(), static_cast<size_t>(4));
}

TEST(lcd_indexed_list_with_a_nested_secret_removes_its_last) {
    tesser::Api api;
    std::vector<NestedAccount> accounts{{"Alice", "a"}, {"Bob", "b"}, {"Carol", "c"}};
    api.list("accounts", accounts).maxSize(4);
    AccountsRig r(api);
    r.tap(LV_SYMBOL_TRASH " Remove");
    CHECK(r.screen.label("OK") == nullptr);
    CHECK_EQ(accounts.size(), static_cast<size_t>(3));
}

// A keyed list matches its rows by key: any of them can go.
TEST(lcd_keyed_list_removal_keeps_own_secrets) {
    tesser::Api api;
    std::vector<Account> accounts{{"Alice", "pw-alice"}, {"Bob", "pw-bob"}, {"Carol", "pw-carol"}};
    api.list("accounts", accounts).maxSize(4).key("name");
    AccountsRig r(api);
    CHECK(r.screen.label("Only the last one can be removed") == nullptr);
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(accounts.size(), static_cast<size_t>(2));
    if (accounts.size() != 2) return;
    CHECK_EQ(accounts[0].name + accounts[0].password, "Bobpw-bob");
    CHECK_EQ(accounts[1].name + accounts[1].password, "Carolpw-carol");
}

TEST(lcd_array) {
    RichRig r;
    r.open("/lists");
    lv_obj_t* card = lv_obj_get_parent(r.screen.label("Gains"));
    lv_obj_t* add = lcd::Screen::label(LV_SYMBOL_PLUS " Add", card);
    CHECK(add != nullptr);
    if (!add) return;
    r.screen.tap(add, r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.gains.size(), static_cast<size_t>(3));
    if (r.node.gains.size() == 3) CHECK_EQ(r.node.gains[2], 0);  // the range's lowest
    card = lv_obj_get_parent(r.screen.label("Gains"));
    lv_obj_t* second = lcd::Screen::label("2", card);
    CHECK(second != nullptr);
    if (second) r.screen.tap(second, r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.ui.current(), "/lists/gains/1");
    lv_obj_t* l = r.screen.label("Value");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (slider) {
        r.screen.tap(slider, r.each, 0.999f, 0.5f);
        r.screen.run(300, r.each);
    }
    if (r.node.gains.size() > 1) CHECK(r.node.gains[1] > 95);  // near the top: a tap's precision
}

// ---- Two buttons: an encoder (the T-Display) -------------------------------

namespace {

// The small node on a 240x135 screen, driven by an encoder.
struct Buttons {
    Node node;
    tesser::LocalClient client{node.api};
    lcd::Screen screen{240, 135};
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    Buttons() {
        ui.input(screen.encoder());
        ui.begin("/");
        screen.run(300, each);
    }
    lv_obj_t* focused() { return lv_group_get_focused(ui.group()); }
    // Turns until the focus is on `obj` (at most 30 steps).
    bool focus(lv_obj_t* obj) {
        for (int i = 0; i < 30 && focused() != obj; i++) screen.turn(1, each);
        return focused() == obj;
    }
};

}  // namespace

TEST(lcd_encoder_navigates) {
    Buttons b;
    CHECK(b.ui.current().empty());
    // The first entry is focused; the next one is More.
    lv_obj_t* lamp = b.screen.label("Lamp");
    CHECK(lamp && b.focused() == lv_obj_get_parent(lamp));
    b.screen.push(b.each);
    b.screen.run(300, b.each);
    CHECK_EQ(b.ui.current(), "/lamp");
    // The page's first control, not the back button.
    lv_obj_t* press = b.screen.label("Press");
    CHECK(press && b.focused() == lv_obj_get_parent(press));
    b.screen.push(b.each);
    CHECK_EQ(b.node.presses, 1);
    b.ui.escape();
    b.screen.run(300, b.each);
    CHECK(b.ui.current().empty());
}

TEST(lcd_encoder_edits_a_slider) {
    Buttons b;
    b.ui.open("/lamp");
    b.screen.run(300, b.each);
    lv_obj_t* l = b.screen.label("Level");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    CHECK(slider && b.focus(slider));
    if (!slider) return;
    b.screen.push(b.each);  // edit
    CHECK(lv_group_get_editing(b.ui.group()));
    b.screen.turn(2, b.each);  // two twentieths of 0..100
    b.screen.run(300, b.each);
    CHECK_EQ(b.node.level, 20);
    b.ui.escape();  // leaves editing, stays on the page
    b.screen.run(100, b.each);
    CHECK(!lv_group_get_editing(b.ui.group()));
    CHECK_EQ(b.ui.current(), "/lamp");
}

TEST(lcd_encoder_turns_a_knob) {
    Buttons b;
    b.ui.open("/dials");
    b.screen.run(300, b.each);
    lv_obj_t* knob = b.screen.control("Turn");
    CHECK(knob && lv_obj_check_type(knob, &lv_arc_class) && b.focus(knob));
    if (!knob) return;
    b.screen.push(b.each);  // edit
    b.screen.turn(2, b.each);  // two twentieths of 0..100
    b.screen.run(300, b.each);
    CHECK_EQ(b.node.turn, 30);
}

TEST(lcd_encoder_answers_a_question) {
    Buttons b;
    b.ui.open("/lamp");
    b.screen.run(300, b.each);
    lv_obj_t* reset = b.screen.label("Reset");
    CHECK(reset && b.focus(lv_obj_get_parent(reset)));
    if (!reset) return;
    b.screen.push(b.each);
    CHECK(b.screen.label("Reset the lamp?") != nullptr);
    // Cancel first; the page behind can't take the focus.
    b.screen.turn(1, b.each);
    b.screen.turn(1, b.each);
    b.screen.turn(1, b.each);
    b.screen.push(b.each);  // OK, three turns round two buttons
    CHECK_EQ(b.node.resets, 1);
    CHECK(b.screen.label("Reset the lamp?") == nullptr);
}

TEST(lcd_encoder_types_with_the_keyboard) {
    Buttons b;
    b.ui.open("/lamp");
    b.screen.run(300, b.each);
    lv_obj_t* name = b.screen.control("Name");
    CHECK(name && b.focus(name));
    if (!name) return;
    b.screen.push(b.each);  // opens the keyboard, which takes the encoder
    lv_obj_t* kb = lv_obj_get_child(lv_display_get_screen_active(b.screen.display()), -1);
    CHECK(kb && lv_obj_check_type(kb, &lv_keyboard_class) && !lv_obj_is_hidden(kb));
    b.ui.escape();  // cancel: the value again
    b.screen.run(100, b.each);
    CHECK(kb && lv_obj_is_hidden(kb));
    CHECK_EQ(std::string(lv_textarea_get_text(name)), "lamp");
    b.ui.escape();
    b.screen.run(300, b.each);
    CHECK(b.ui.current().empty());
}

// ---- Access, sign-in, choices, conditions, keep-alives, glyphs ------------

namespace {

struct Creds {
    std::string name;
    std::string password;
};
void describe(tesser::Object& o, Creds& c) {
    o.value("name", c.name);
    o.value("password", c.password).secret();
}

struct Secure {
    tesser::Api api;
    int open = 1;
    int locked = 2;
    std::string pick = "Sun";
    std::string slot;  // ui.optionsLabel and an empty choice (ui.placeholder)
    std::string who = "Moon";
    std::string only;  // ui.optionsWhere: the rows named as `who`
    std::vector<Source> sources{{"Sun", 120, true}, {"Moon", 200, false}};
    bool flag = false;
    int gated = 5;
    double output = 0;
    int outputs = 0;  // writes of the kept-alive output
    int jogs = 0;
    std::string token;  // what the login handed out

    Secure() {
        auto& s = api.object("settings").label("Settings");
        s.value("open", open);
        s.value("locked", locked).writeAccess(tesser::Access::Admin);
        s.value("pick", pick).ui("options", "/lists/sources");
        s.value("slot", slot).ui("options", "/lists/sources").ui("optionsLabel", "az").ui("placeholder", "any");
        s.value("who", who);
        s.value("only", only).ui("options", "/lists/sources").ui("optionsWhere", "name=who");
        s.value("gated", gated).ui("visibleWhen", "/other/flag=true");
        s.value("output", [this] { return output; },
                [this](double v) {
                    output = v;
                    outputs++;
                })
            .range(-1, 1)
            .step(0.01)
            .ui("keepalive", 200);
        s.action("jog", [this] { jogs++; }).label("Jog \xE2\x88\x92");  // a minus sign, U+2212
        api.object("other").value("flag", flag);
        api.object("lists").list("sources", sources).key("name");
        auto& a = api.object("auth").label("Auth");
        a.action("login", [this](const Creds& c, tesser::Call& call) {
             if (c.password != "pw") {
                 call.fail(tesser::Status::Unauthorized, "wrong password");
                 return;
             }
             token = "t-" + c.name;
             std::string t = token;
             call.replyWith([t](tesser::JsonWriter& w) {
                 w.beginObject();
                 w.key("token");
                 w.string(t);
                 w.endObject();
             });
         })
            .label("Sign in")
            .ui("auth", "login")
            .ui("hidden");
        a.action("whoami", [](tesser::Call& call) {
             const char* level = tesser::toString(call.client().level());
             call.replyWith([level](tesser::JsonWriter& w) {
                 w.beginObject();
                 w.key("access");
                 w.string(level);
                 w.endObject();
             });
         })
            .ui("auth", "whoami")
            .ui("hidden");
    }
};

struct SecureRig {
    Secure node;
    tesser::LocalClient client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::string signedNode, signedToken;
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    SecureRig() {
        client.setAccess(tesser::Access::User);  // not admin until signed in
        ui.onSignIn([this](const std::string& n, const std::string&, const std::string& t) {
            signedNode = n;
            signedToken = t;
            client.setAccess(tesser::Access::Admin);  // what presenting the token gives
        });
        ui.begin("/");
        screen.run(300, each);
    }
    void open(const char* path) {
        ui.open(path);
        screen.run(400, each);
    }
};

}  // namespace

TEST(lcd_glyphs_without_a_font_fall_back) {
    SecureRig r;
    r.open("/settings");
    CHECK(r.screen.label("Jog -") != nullptr);  // the minus sign, as the font has none
}

TEST(lcd_access_levels_disable) {
    SecureRig r;
    r.open("/settings");
    lv_obj_t* open = r.screen.control("Open");
    lv_obj_t* locked = r.screen.control("Locked");
    CHECK(open && locked);
    if (!open || !locked) return;
    // The client is a user (whoami): the admin's value can't be changed.
    CHECK(!lv_obj_has_state(textareaOf(open), LV_STATE_DISABLED));
    CHECK(lv_obj_has_state(textareaOf(locked), LV_STATE_DISABLED));
    // Signing in: the header's button, showing the level, then the
    // login's fields.
    lv_obj_t* signIn = r.screen.label("user");
    CHECK(signIn != nullptr);
    if (!signIn) return;
    r.screen.tap(signIn, r.each);
    r.screen.run(400, r.each);
    lv_obj_t* name = r.screen.control("Name");
    lv_obj_t* password = r.screen.control("Password");
    CHECK(name && password);
    if (!name || !password) return;
    auto type = [&](lv_obj_t* ta, const char* text) {
        r.screen.tap(ta, r.each);
        lv_textarea_set_text(ta, text);
        lv_obj_send_event(ta, LV_EVENT_READY, nullptr);
        r.screen.run(100, r.each);
    };
    type(name, "leo");
    type(password, "pw");
    // The login's button is the action's label; the header's says the same.
    lv_obj_t* card = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(name)));
    lv_obj_t* button = lcd::Screen::label("Sign in", card);
    CHECK(button != nullptr);
    if (button) r.screen.tap(button, r.each);
    r.screen.run(500, r.each);
    CHECK_EQ(r.signedToken, "t-leo");
    CHECK_EQ(r.signedNode, "/");
    CHECK_EQ(r.ui.current(), "/settings");  // back where it was
    CHECK(r.screen.label("admin") != nullptr);  // the header's level
    lv_obj_t* lockedNow = r.screen.control("Locked");
    CHECK(lockedNow && !lv_obj_has_state(textareaOf(lockedNow), LV_STATE_DISABLED));
}

TEST(lcd_choices_from_a_keyed_list) {
    SecureRig r;
    r.open("/settings");
    lv_obj_t* dd = r.screen.control("Pick");
    CHECK(dd && lv_obj_check_type(dd, &lv_dropdown_class));
    if (!dd) return;
    CHECK_EQ(std::string(lv_dropdown_get_options(dd)), "Sun\nMoon");
    CHECK_EQ(lv_dropdown_get_selected(dd), 0u);
    lv_dropdown_set_selected(dd, 1);
    lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, nullptr);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.pick, "Moon");
}

TEST(lcd_choices_labelled_by_their_rows) {
    SecureRig r;
    r.open("/settings");
    lv_obj_t* dd = r.screen.control("Slot");
    CHECK(dd && lv_obj_check_type(dd, &lv_dropdown_class));
    if (!dd) return;
    // The empty choice first, labelled with the placeholder; each row's key,
    // then its az (ui.optionsLabel), from the list's row schema.
    CHECK_EQ(std::string(lv_dropdown_get_options(dd)), "any\nSun | 120\nMoon | 200");
    CHECK_EQ(lv_dropdown_get_selected(dd), 0u);
    lv_dropdown_set_selected(dd, 2);
    lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, nullptr);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.slot, "Moon");
    lv_dropdown_set_selected(dd, 0);
    lv_obj_send_event(dd, LV_EVENT_VALUE_CHANGED, nullptr);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.slot, "");
}

TEST(lcd_choices_narrowed_by_optionsWhere) {
    SecureRig r;
    r.open("/settings");
    lv_obj_t* dd = r.screen.control("Only");
    CHECK(dd && lv_obj_check_type(dd, &lv_dropdown_class));
    if (!dd) return;
    // Only the row whose name is the page's `who` value ("Moon") is a choice.
    CHECK_EQ(std::string(lv_dropdown_get_options(dd)), "Moon");
}

TEST(lcd_conditions_outside_the_page) {
    SecureRig r;
    r.open("/settings");
    // Shown when /other/flag is true: read by a subscription of its own.
    CHECK(r.screen.label("Gated") == nullptr);  // hidden
    CHECK(r.screen.label("Open") != nullptr);
    tesser::LocalClient other(r.node.api);
    other.set("/other/flag", "true");
    other.process();
    r.screen.run(400, r.each);
    CHECK(r.screen.label("Gated") != nullptr);
}

TEST(lcd_keepalive_resends) {
    SecureRig r;
    r.open("/settings");
    lv_obj_t* l = r.screen.label("Output");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (!slider) return;
    r.screen.tap(slider, r.each, 0.75f, 0.5f);
    r.screen.run(100, r.each);
    int after = r.node.outputs;
    CHECK(r.node.output > 0.3);
    r.screen.run(1000, r.each);
    CHECK(r.node.outputs - after >= 4);  // every 200 ms while not 0
    // Its button back to 0, and no more re-sends.
    lv_obj_t* zero = lcd::Screen::label("0", lv_obj_get_parent(l));
    CHECK(zero != nullptr);
    if (!zero) return;
    r.screen.tap(zero, r.each);
    r.screen.run(200, r.each);
    CHECK_EQ(r.node.output, 0.0);
    int stopped = r.node.outputs;
    r.screen.run(1000, r.each);
    CHECK_EQ(r.node.outputs, stopped);
}

// ---- Peers behind a gateway (the remote controller) -----------------------

namespace {

// The demo tree: a gateway with peers behind an in-memory NowTP link.
struct Gateway {
    trees::Demo demo;
    tesser::LocalClient client{demo.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        uint32_t now = lv_tick_get();
        demo.pump(now);
        demo.api.poll(now);
        ui.loop();
    };

    Gateway() {
        ui.begin("/");
        screen.run(300, each);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (!l) return;
        screen.tap(l, each);
        screen.run(400, each);
    }
    // A menu entry's online dot: green or grey.
    bool online(const char* text) {
        lv_obj_t* l = screen.label(text);
        if (!l) return false;
        lv_obj_t* d = lv_obj_get_child(lv_obj_get_parent(l), 1);
        lv_color_t c = lv_obj_get_style_bg_color(d, LV_PART_MAIN);
        return lv_color_eq(c, lv_palette_main(LV_PALETTE_GREEN));
    }
};

}  // namespace

TEST(lcd_peers_in_the_menu) {
    Gateway g;
    CHECK(g.screen.label("Nodes") != nullptr);
    CHECK(g.screen.label("porch-lamp") != nullptr);
    CHECK(g.online("porch-lamp"));
    CHECK(!g.online("kitchen-lamp"));
}

TEST(lcd_peer_opens_on_its_menu) {
    Gateway g;
    g.tap("porch-lamp");
    CHECK_EQ(g.ui.current(), "/peers/porch-lamp");
    CHECK(g.screen.label("Porch lamp") != nullptr);  // its label, as the title
    CHECK(g.screen.label("Sensors") != nullptr);
    g.tap("Lamp");
    CHECK_EQ(g.ui.current(), "/peers/porch-lamp/lamp");
    if (getenv("LCD_SHOT")) g.screen.png(getenv("LCD_SHOT"));
    lv_obj_t* sw = g.screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));
    g.screen.tap(sw, g.each);
    g.screen.run(400, g.each);
    CHECK(!g.demo.porch.on);  // written over the link
    // And the other way: the peer's own change, forwarded.
    g.demo.porch.on = true;
    g.screen.run(600, g.each);
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));
    g.ui.back();
    g.screen.run(300, g.each);
    CHECK_EQ(g.ui.current(), "/peers/porch-lamp");
    g.ui.back();
    g.screen.run(300, g.each);
    CHECK(g.ui.current().empty());
}

// Views (section 8): first in the menu, their items from several nodes.
TEST(lcd_view_shows_several_nodes) {
    Gateway g;
    g.tap("Overview");
    CHECK_EQ(g.ui.current(), "/_ui/overview");
    CHECK(!g.ui.loading());
    CHECK(g.screen.label("Power") != nullptr);
    CHECK(g.screen.label("Motor") != nullptr);
    CHECK(g.screen.label("Live values from every node.") != nullptr);
    // This node's values, live.
    g.demo.temperature = 30.5f;
    g.demo.api.changed("/sensors/temperature");
    g.screen.run(400, g.each);
    lv_obj_t* t = g.screen.label("Temperature");
    CHECK(t != nullptr);
    if (t) CHECK_EQ(std::string(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(t), -1))), "30.5 °C");
    // A peer's: its switch follows it, and writes to it.
    lv_obj_t* sw = g.screen.control("porch-lamp");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    bool was = g.demo.porch.on;
    CHECK_EQ(lv_obj_has_state(sw, LV_STATE_CHECKED), was);
    lv_obj_scroll_to_view_recursive(sw, LV_ANIM_OFF);
    g.screen.tap(sw, g.each);
    g.screen.run(400, g.each);
    CHECK_EQ(g.demo.porch.on, !was);
    g.demo.porch.on = was;
    g.demo.porch.api.changed("/lamp/on");
    g.screen.run(800, g.each);
    CHECK_EQ(lv_obj_has_state(sw, LV_STATE_CHECKED), was);
    // A node that is off, or without such a path.
    CHECK(g.screen.label("kitchen-lamp: unavailable") != nullptr);
    CHECK(g.screen.label("heliostat-3: unavailable") != nullptr);
    // A link opens its page; back is the view again.
    g.tap("Motor page");
    CHECK_EQ(g.ui.current(), "/motor");
    g.ui.back();
    g.screen.run(400, g.each);
    CHECK_EQ(g.ui.current(), "/_ui/overview");
    // Leaving gives every subscription back.
    g.ui.back();
    g.screen.run(400, g.each);
    CHECK(g.ui.current().empty());
    CHECK(g.screen.label("Overview") != nullptr);
}

// A peer's own views come first in its menu; their paths are the peer's.
TEST(lcd_view_of_a_peer) {
    Gateway g;
    g.tap("porch-lamp");
    g.tap("Porch");
    CHECK_EQ(g.ui.current(), "/peers/porch-lamp/_ui/porch");
    lv_obj_t* sw = g.screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    bool was = g.demo.porch.on;
    g.screen.tap(sw, g.each);
    g.screen.run(400, g.each);
    CHECK_EQ(g.demo.porch.on, !was);
}

// A view that is gone (firmware updated) says so.
TEST(lcd_view_unknown) {
    Gateway g;
    g.ui.open("/_ui/gone");
    g.screen.run(300, g.each);
    CHECK(g.screen.label("Retry") != nullptr);
}

TEST(lcd_menu_follows_peers) {
    Gateway g;
    CHECK(!g.online("kitchen-lamp"));
    g.demo.hear("kitchen-lamp", true);
    g.screen.run(1500, g.each);
    CHECK(g.online("kitchen-lamp"));
    CHECK(g.screen.label("garden") == nullptr);
    g.demo.hear("garden", true);
    g.screen.run(1500, g.each);
    CHECK(g.screen.label("garden") != nullptr);
    g.demo.hear("garden", false);
    g.screen.run(1500, g.each);
    CHECK(!g.online("garden"));
}

TEST(lcd_offline_peer) {
    Gateway g;
    g.tap("porch-lamp");
    g.tap("Lamp");
    CHECK_EQ(g.ui.current(), "/peers/porch-lamp/lamp");
    lv_obj_t* sw = g.screen.control("On");
    CHECK(sw && !lv_obj_has_state(sw, LV_STATE_DISABLED));
    g.demo.hear("porch-lamp", false);
    g.screen.run(1500, g.each);
    CHECK(sw && lv_obj_has_state(sw, LV_STATE_DISABLED));  // offline: nothing to change
    g.demo.hear("porch-lamp", true);
    g.screen.run(1500, g.each);
    CHECK(sw && !lv_obj_has_state(sw, LV_STATE_DISABLED));
    if (sw) g.screen.tap(sw, g.each);
    g.screen.run(400, g.each);
    CHECK(!g.demo.porch.on);  // written again once back
}

// ---- A hold button through a busy gateway --------------------------------

namespace {

// A node whose hold action's calls wait for answer(), as a gateway's
// forwarded calls do; it refuses the first `refuse` releases for want of
// room (pending_limit).
struct Jog {
    tesser::Api api;
    Jog() { api.object("motor").action("jog", [](bool) {}).ui("widget", "hold"); }
};

struct Gatekeeper : tesser::LocalClient {
    using LocalClient::LocalClient;
    std::vector<std::string> sent;  // the bodies of /motor/jog's calls
    std::vector<std::pair<std::string, ResponseHandler>> held;
    int refuse = 0;
    bool request(tesser::Op op, std::string_view path, std::string_view body, ResponseHandler done,
                 const tesser::Query& query) override {
        if (op != tesser::Op::Set || path != "/motor/jog") return LocalClient::request(op, path, body, std::move(done), query);
        sent.emplace_back(body);
        held.emplace_back(std::string(body), std::move(done));
        return true;
    }
    void answer() {
        auto calls = std::move(held);
        held.clear();
        for (auto& c : calls) {
            JsonDocument d;
            bool refused = c.first == "false" && refuse > 0 && refuse-- > 0;
            if (refused) {
                d["error"] = "busy";
                d["reason"] = "pending_limit";
            }
            if (c.second) c.second(refused ? tesser::Status::Busy : tesser::Status::Ok, d.as<JsonVariantConst>());
        }
    }
};

}  // namespace

TEST(lcd_hold_waits_and_releases) {
    Jog node;
    Gatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/motor");
    screen.run(300, each);
    lv_obj_t* l = screen.label("Jog");
    CHECK(l != nullptr);
    if (!l) return;
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    screen.press((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    // Unanswered, the true isn't repeated.
    screen.run(1000, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    // Answered, it is, every 300 ms.
    client.answer();
    screen.run(320, each);
    CHECK_EQ(client.sent.size(), size_t(2));
    client.refuse = 2;
    screen.release();
    screen.run(20, each);
    // The release goes at once, a repeat in flight or not; refused, again.
    CHECK_EQ(client.sent.back(), std::string("false"));
    for (int i = 0; i < 3; i++) {
        client.answer();
        screen.run(250, each);
    }
    std::vector<std::string> expected = {"true", "true", "false", "false", "false"};
    CHECK(client.sent == expected);
}

namespace {

// A client whose /lamp/press calls wait for answer(), as a gateway's
// forwarded calls do.
struct PressGatekeeper : tesser::LocalClient {
    using LocalClient::LocalClient;
    std::vector<std::string> sent;  // the bodies of /lamp/press's calls
    std::vector<ResponseHandler> held;
    bool request(tesser::Op op, std::string_view path, std::string_view body, ResponseHandler done,
                 const tesser::Query& query) override {
        if (op != tesser::Op::Set || path != "/lamp/press") return LocalClient::request(op, path, body, std::move(done), query);
        sent.emplace_back(body);
        held.emplace_back(std::move(done));
        return true;
    }
    void answerNoAnswer() {
        auto calls = std::move(held);
        held.clear();
        for (auto& done : calls) {
            JsonDocument d;
            d["error"] = "timeout";
            d["reason"] = "no_answer";
            d["path"] = "/lamp/press";
            d["message"] = "remote node didn't answer";
            if (done) done(tesser::Status::Timeout, d.as<JsonVariantConst>());
        }
    }
    void answerPeerOffline() {
        auto calls = std::move(held);
        held.clear();
        for (auto& done : calls) {
            JsonDocument d;
            d["error"] = "timeout";
            d["reason"] = "peer_offline";
            d["path"] = "/lamp/press";
            d["message"] = "peer offline";
            if (done) done(tesser::Status::Timeout, d.as<JsonVariantConst>());
        }
    }
};

}  // namespace

TEST(lcd_action_timeout_no_answer_warns) {
    // Scenario: Press is tapped on /lamp, its set is held, then answered
    // Status::Timeout with reason "no_answer" and message "remote node
    // didn't answer". The action may have run, so the UI must show a warn
    // toast "The action wasn't confirmed", not the raw relay message as an
    // error, and must not send the call again.
    Node node;
    PressGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* press = screen.label("Press");
    CHECK(press != nullptr);
    if (!press) return;
    screen.tap(press, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    client.answerNoAnswer();
    screen.run(50, each);
    CHECK(screen.label("The action wasn't confirmed") != nullptr);
    CHECK(screen.label("Press: remote node didn't answer") == nullptr);
    CHECK_EQ(client.sent.size(), size_t(1));
}

TEST(lcd_action_timeout_peer_offline_errors) {
    // Scenario: Press is tapped on /lamp, its set is held, then answered
    // Status::Timeout with reason "peer_offline" and message "peer
    // offline". The call never left, so it is an error as before: the
    // toast shows "Press: peer offline", not the unconfirmed-action warn.
    Node node;
    PressGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* press = screen.label("Press");
    CHECK(press != nullptr);
    if (!press) return;
    screen.tap(press, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    client.answerPeerOffline();
    screen.run(50, each);
    CHECK(screen.label("Press: peer offline") != nullptr);
    CHECK(screen.label("The action wasn't confirmed") == nullptr);
    CHECK_EQ(client.sent.size(), size_t(1));
}

namespace {

// A client whose /lamp/on sets and gets wait for answer(), as a gateway's
// forwarded requests do.
struct WriteGatekeeper : tesser::LocalClient {
    using LocalClient::LocalClient;
    std::vector<std::string> sent;  // the bodies of /lamp/on's sets
    std::vector<ResponseHandler> heldSets;
    std::vector<ResponseHandler> heldGets;
    size_t gets = 0;
    bool request(tesser::Op op, std::string_view path, std::string_view body, ResponseHandler done,
                 const tesser::Query& query) override {
        if (path != "/lamp/on") return LocalClient::request(op, path, body, std::move(done), query);
        if (op == tesser::Op::Set) {
            sent.emplace_back(body);
            heldSets.emplace_back(std::move(done));
        } else if (op == tesser::Op::Get) {
            gets++;
            heldGets.emplace_back(std::move(done));
        } else {
            return LocalClient::request(op, path, body, std::move(done), query);
        }
        return true;
    }
    void answerTimeout(const char* reason, const char* message) {
        auto calls = std::move(heldSets);
        heldSets.clear();
        for (auto& done : calls) {
            JsonDocument d;
            d["error"] = "timeout";
            d["reason"] = reason;
            d["path"] = "/lamp/on";
            d["message"] = message;
            if (done) done(tesser::Status::Timeout, d.as<JsonVariantConst>());
        }
    }
    void answerNoAnswer() { answerTimeout("no_answer", "remote node didn't answer"); }
    void answerPeerOffline() { answerTimeout("peer_offline", "peer offline"); }
    void answerReadBack(bool value) {
        auto calls = std::move(heldGets);
        heldGets.clear();
        for (auto& done : calls) {
            JsonDocument d;
            d.set(value);
            if (done) done(tesser::Status::Ok, d.as<JsonVariantConst>());
        }
    }
};

}  // namespace

TEST(lcd_write_timeout_no_answer_readback_matches) {
    // Scenario: the On switch on /lamp is tapped (off to on), its set is
    // held, then answered Status::Timeout with reason "no_answer" and
    // message "remote node didn't answer". The write may have landed, so
    // the UI must warn "The write wasn't confirmed" and read the path back
    // once; when the read-back shows the written value (on), the toast is
    // dropped and the switch shows the read-back, without sending the
    // write again.
    Node node;
    WriteGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* sw = screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));
    screen.tap(sw, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.sent.back(), std::string("true"));
    CHECK_EQ(client.gets, size_t(0));
    client.answerNoAnswer();
    screen.run(50, each);
    // The optimistic value is restored and the read-back is issued once.
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));
    CHECK(screen.label("The write wasn't confirmed") != nullptr);
    CHECK(screen.label("On: remote node didn't answer") == nullptr);
    CHECK_EQ(client.gets, size_t(1));
    CHECK_EQ(client.sent.size(), size_t(1));
    client.answerReadBack(true);
    screen.run(50, each);
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));  // the read-back
    CHECK(screen.label("The write wasn't confirmed") == nullptr);  // dropped
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.gets, size_t(1));
}

TEST(lcd_write_timeout_no_answer_readback_differs) {
    // Scenario: the On switch on /lamp is tapped (off to on), its set is
    // held, then answered Status::Timeout with reason "no_answer". The
    // read-back shows another value (off, the write did not land): the
    // warn "The write wasn't confirmed" stays and the switch shows the
    // read-back, without sending the write again.
    Node node;
    WriteGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* sw = screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    screen.tap(sw, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.sent.back(), std::string("true"));
    CHECK_EQ(client.gets, size_t(0));
    client.answerNoAnswer();
    screen.run(50, each);
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));  // restored
    CHECK(screen.label("The write wasn't confirmed") != nullptr);
    CHECK_EQ(client.gets, size_t(1));
    CHECK_EQ(client.sent.size(), size_t(1));
    client.answerReadBack(false);  // the write did not land
    screen.run(50, each);
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));  // the read-back
    CHECK(screen.label("The write wasn't confirmed") != nullptr);  // stays
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.gets, size_t(1));
}

TEST(lcd_write_readback_waits_for_the_last_write) {
    // Scenario: On is tapped twice, and both writes are answered no_answer.
    // Only the last one's reply reads the path back.
    Node node;
    WriteGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* sw = screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    screen.tap(sw, each);
    screen.tap(sw, each);
    CHECK_EQ(client.sent.size(), size_t(2));
    client.answerNoAnswer();
    screen.run(50, each);
    CHECK_EQ(client.gets, size_t(1));
}

TEST(lcd_write_readback_keeps_a_newer_toast) {
    // Scenario: a write is unconfirmed, then another one fails before the
    // read-back arrives. The read-back shows the written value: it drops
    // its own toast only, never the error shown since.
    Node node;
    WriteGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* sw = screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    screen.tap(sw, each);
    client.answerNoAnswer();
    screen.run(50, each);
    screen.tap(sw, each);  // the same value again
    client.answerPeerOffline();
    screen.run(50, each);
    CHECK(screen.label("On: peer offline") != nullptr);
    client.answerReadBack(true);
    screen.run(50, each);
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));
    CHECK(screen.label("On: peer offline") != nullptr);
}

TEST(lcd_write_timeout_peer_offline_errors) {
    // Scenario: the On switch on /lamp is tapped, its set is held, then
    // answered Status::Timeout with reason "peer_offline" and message
    // "peer offline". The write never left, so it is an error as before:
    // the toast shows "On: peer offline", the optimistic value is
    // restored, and no read-back is issued.
    Node node;
    WriteGatekeeper client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(300, each);
    ui.open("/lamp");
    screen.run(300, each);
    lv_obj_t* sw = screen.control("On");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    screen.tap(sw, each);
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.gets, size_t(0));
    client.answerPeerOffline();
    screen.run(50, each);
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));  // restored
    CHECK(screen.label("On: peer offline") != nullptr);
    CHECK(screen.label("The write wasn't confirmed") == nullptr);
    CHECK_EQ(client.sent.size(), size_t(1));
    CHECK_EQ(client.gets, size_t(0));  // no read-back
}

namespace {

// A motor's register dump: a long read-only list beside other values.
struct Register {
    std::string name;
    int value = 0;
};
struct LongList {
    tesser::Api api;
    std::vector<Register> regs;
    int speed = 1;
    explicit LongList(size_t n) : regs(n) {
        for (size_t i = 0; i < n; i++) {
            regs[i].name = "R" + std::to_string(i);
            regs[i].value = static_cast<int>(i);
        }
        auto& m = api.object("motor");
        m.value("speed", speed);
        m.list("registers", regs, [](tesser::Object& o, Register& r) {
             o.value("name", r.name);
             o.value("value", r.value);
         })
            .readOnly()
            .key("name");
        api.object("more").value("speed", speed);
    }
};

}  // namespace

// Each row costs heap (~700 bytes on an ESP32): beside other things, a list
// longer than 16 is a row opening it on its own page, which draws 64 rows.
TEST(lcd_long_list_opens_on_its_own_page) {
    LongList node(70);
    tesser::LocalClient client(node.api);
    lcd::Screen screen;
    tesserui::LvglUi ui(client, screen.display());
    std::function<void()> each = [&] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(200, each);
    ui.open("/motor");
    screen.run(300, each);
    CHECK(screen.label("Speed") != nullptr);
    CHECK(screen.label("R0") == nullptr);
    lv_obj_t* all = screen.label("Show all 70");
    CHECK(all != nullptr);
    screen.tap(all, each);
    screen.run(300, each);
    CHECK_EQ(ui.current(), std::string("/motor/registers"));
    CHECK(screen.label("R0") != nullptr);
    CHECK(screen.label("R63") != nullptr);
    CHECK(screen.label("R64") == nullptr);
    CHECK(screen.label("and 6 more") != nullptr);
    // A short list stays where it is.
    node.regs.resize(16);
    node.api.changed("/motor/registers");
    ui.back();
    screen.run(400, each);
    CHECK(screen.label("R15") != nullptr);
    CHECK(screen.label("Show all 16") == nullptr);
}

// A log (ui.widget "log"): its events as lines, oldest dropped past
// ui.lines, ESP-IDF's errors in colour, and a button that clears them.
TEST(lcd_log_lines) {
    Rig r;
    r.open("/sys");
    CHECK(r.screen.label("Log") != nullptr);
    lv_obj_t* clear = r.screen.label("Clear");
    CHECK(clear != nullptr);
    if (!clear) return;
    // A label per line, so each has its own colour (section 4). A render
    // remakes them, so each is found again after a line arrives.
    r.node.log->emit("I demo: tick");
    r.screen.run(200, r.each);
    lv_obj_t* tick = r.screen.label("I demo: tick");
    CHECK(tick != nullptr);
    // An ESP-IDF error is red, a warning amber, a plain line the theme's.
    r.node.log->emit("E sensor: read timed out");
    r.screen.run(200, r.each);
    lv_obj_t* error = r.screen.label("E sensor: read timed out");
    CHECK(error && lv_color_eq(lv_obj_get_style_text_color(error, LV_PART_MAIN), lv_palette_main(LV_PALETTE_RED)));
    lv_obj_t* plain = r.screen.label("I demo: tick");
    CHECK(plain && !lv_color_eq(lv_obj_get_style_text_color(plain, LV_PART_MAIN), lv_palette_main(LV_PALETTE_RED)));
    r.node.log->emit("W mqtt: no broker");
    r.screen.run(200, r.each);
    lv_obj_t* warn = r.screen.label("W mqtt: no broker");
    CHECK(warn && lv_color_eq(lv_obj_get_style_text_color(warn, LV_PART_MAIN), lv_palette_main(LV_PALETTE_AMBER)));
    // Past ui.lines (3), the oldest goes; the newest is kept.
    for (int i = 0; i < 3; i++) {
        r.node.log->emit(i == 2 ? "I demo: last" : (std::string("I demo: ") + std::to_string(i)).c_str());
        r.screen.run(120, r.each);
    }
    CHECK(r.screen.label("I demo: tick") == nullptr);
    CHECK(r.screen.label("I demo: last") != nullptr);
    // Clear empties it.
    r.screen.tap(clear, r.each);
    r.screen.run(150, r.each);
    CHECK(r.screen.label("I demo: last") == nullptr);
}

// ---- Slow answers -----------------------------------------------------------

namespace {

// A client whose requests of one kind, at one path, wait for answer(), as
// those of a slow gateway do.
struct Holder : tesser::LocalClient {
    using LocalClient::LocalClient;
    struct Call {
        tesser::Op op;
        std::string path, body;
        ResponseHandler done;
        tesser::Query query;
        std::string keys;
    };
    tesser::Op op = tesser::Op::Set;
    std::string path;  // held; empty: none
    std::vector<Call> held;
    std::vector<std::string> sent;  // every "path body" written, and "unsub path"
    bool request(tesser::Op o, std::string_view p, std::string_view body, ResponseHandler done,
                 const tesser::Query& query) override {
        if (o == tesser::Op::Set) sent.push_back(std::string(p) + " " + std::string(body));
        if (o == tesser::Op::Unsubscribe) sent.push_back("unsub " + std::string(p));
        if (path.empty() || o != op || p != path) return LocalClient::request(o, p, body, std::move(done), query);
        held.push_back({o, std::string(p), std::string(body), std::move(done), query, std::string(query.keys)});
        return true;
    }
    // Lets those held through, and what follows.
    void answer() {
        path.clear();
        auto calls = std::move(held);
        held.clear();
        for (Call& c : calls) {
            c.query.keys = c.keys;
            LocalClient::request(c.op, c.path, c.body, std::move(c.done), c.query);
        }
    }
    size_t count(const char* what) const {
        size_t n = 0;
        for (const std::string& s : sent) n += s == what;
        return n;
    }
};

template <typename N>
struct SlowRig {
    N node;
    Holder client{node.api};
    lcd::Screen screen;
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    SlowRig() {
        ui.begin("/");
        screen.run(200, each);
    }
    void open(const char* path) {
        ui.open(path);
        screen.run(300, each);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (l) screen.tap(l, each);
        screen.run(300, each);
    }
    void press(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (!l) return;
        lv_area_t a;
        lv_obj_get_coords(l, &a);
        screen.press((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    }
};

// A jog button enabled while the motor is ready.
struct Motor {
    tesser::Api api;
    bool ready = true;
    bool jogging = false;
    Motor() {
        auto& m = api.object("motor");
        m.value("ready", ready);
        m.action("jog", [this](bool on) { jogging = on; }).ui("widget", "hold").ui("enabledWhen", "ready=true");
    }
};

}  // namespace

struct Guest {
    std::string name;
};
void describe(tesser::Object& o, Guest& g) { o.value("name", g.name); }
struct Guests {
    tesser::Api api;
    std::vector<Guest> accounts{{"Alice"}, {"Bob"}, {"Carol"}};
    Guests() { api.list("accounts", accounts).maxSize(4); }
};

// The list is written whole: with none read yet, "the others" were none.
TEST(lcd_remove_waits_for_the_list) {
    SlowRig<Guests> r;
    r.open("/accounts");
    r.client.op = tesser::Op::Subscribe;
    r.client.path = "/accounts";
    r.tap("Bob");
    CHECK_EQ(r.ui.current(), std::string("/accounts/1"));
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(r.node.accounts.size(), size_t(3));
    r.client.answer();
    r.screen.run(300, r.each);
    r.tap(LV_SYMBOL_TRASH " Remove");
    r.tap("OK");
    CHECK_EQ(r.node.accounts.size(), size_t(2));
}

// The same for a set of flags, written whole too.
TEST(lcd_flags_wait_for_their_value) {
    SlowRig<Rich> r;
    r.client.op = tesser::Op::Subscribe;
    r.client.path = "/misc";
    r.open("/misc");
    lv_obj_t* flags = r.screen.control("Days");
    CHECK(flags != nullptr);
    if (!flags) return;
    r.screen.tap(lv_obj_get_child(flags, 1), r.each);
    CHECK_EQ(r.node.days, 0x05);
    r.client.answer();
    r.screen.run(300, r.each);
    CHECK(!lv_obj_has_state(lv_obj_get_child(flags, 1), LV_STATE_CHECKED));
    r.screen.tap(lv_obj_get_child(flags, 1), r.each);
    CHECK_EQ(r.node.days, 0x07);
}

// A field edited while the form's patch is in flight isn't in it.
TEST(lcd_form_keeps_what_is_edited_meanwhile) {
    SlowRig<Rich> r;
    r.open("/target");
    auto slider = [&](const char* text) {
        lv_obj_t* l = r.screen.label(text);
        return l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    };
    lv_obj_t* az = slider("Az");
    lv_obj_t* el = slider("El");
    CHECK(az && el);
    if (!az || !el) return;
    r.screen.tap(az, r.each, 0.5f, 0.5f);
    r.client.path = "/target";
    r.tap("Go");
    CHECK_EQ(r.client.held.size(), size_t(1));
    r.screen.tap(el, r.each, 0.9f, 0.5f);
    int32_t edited = lv_slider_get_value(el);
    CHECK(edited > 7000);
    r.client.answer();
    r.screen.run(300, r.each);
    CHECK(r.node.az > 150);
    CHECK_EQ(lv_slider_get_value(el), edited);
    r.tap("Go");
    CHECK(r.node.el > 70);
}

// LVGL tells a disabled button nothing, its release included: the calls went
// on without a finger, and moved the motor once it was ready again.
TEST(lcd_hold_ends_when_disabled) {
    SlowRig<Motor> r;
    r.open("/motor");
    r.press("Jog");
    r.screen.run(400, r.each);
    CHECK(r.node.jogging);
    r.node.ready = false;
    r.node.api.changed("/motor/ready");
    r.screen.run(400, r.each);
    CHECK(!r.node.jogging);
    r.screen.release();
    r.screen.run(100, r.each);
    r.node.ready = true;
    r.node.api.changed("/motor/ready");
    size_t calls = r.client.count("/motor/jog true");
    r.screen.run(1000, r.each);
    CHECK(!r.node.jogging);
    CHECK_EQ(r.client.count("/motor/jog true"), calls);
}

// Leaving the page releases it (section 7.4).
TEST(lcd_hold_ends_with_its_page) {
    SlowRig<Motor> r;
    r.open("/motor");
    r.press("Jog");
    r.screen.run(400, r.each);
    CHECK(r.node.jogging);
    r.ui.back();
    r.screen.run(400, r.each);
    CHECK(!r.node.jogging);
    r.screen.release();
}

// back() from the application's code: the page goes at LVGL's next pass, and
// a reply may come first.
TEST(lcd_reply_between_back_and_the_menu) {
    SlowRig<Node> r;
    r.open("/lamp");
    r.client.path = "/lamp/on";
    r.screen.tap(r.screen.control("On"), r.each);
    CHECK_EQ(r.client.held.size(), size_t(1));
    r.client.answer();
    r.ui.back();
    r.ui.loop();
    r.screen.run(300, r.each);
    CHECK(r.node.on);
    CHECK(r.ui.current().empty());
}

// Through a slow gateway, re-sends would pile up past its maxPending, and
// the write that stops the motor be refused (section 7.4).
TEST(lcd_keepalive_waits_for_its_answer) {
    SlowRig<Secure> r;
    r.node.output = 0.5;
    r.client.path = "/settings/output";
    r.open("/settings");
    r.screen.run(2000, r.each);
    CHECK_EQ(r.client.held.size(), size_t(1));
    r.client.answer();
    int before = r.node.outputs;
    r.screen.run(1000, r.each);
    CHECK(r.node.outputs - before >= 4);
}

// A subscription that timed out may have been taken: given back with its
// page, or such orphans fill the client's 4.
TEST(lcd_timed_out_subscription_is_given_back) {
    SlowRig<Node> r;
    r.client.op = tesser::Op::Subscribe;
    r.client.path = "/lamp";
    r.open("/lamp");
    CHECK_EQ(r.client.held.size(), size_t(1));
    if (r.client.held.empty()) return;
    JsonDocument none;
    r.client.held[0].done(tesser::Status::Timeout, none.as<JsonVariantConst>());
    r.client.held.clear();
    r.ui.back();
    r.screen.run(300, r.each);
    CHECK_EQ(r.client.count("unsub /lamp"), size_t(1));
}

// A double holds integers up to 2^53 only: a serial number shown and
// confirmed as it was, or with its last digit changed, was written rounded.
TEST(lcd_64_bit_integers_stay_exact) {
    struct Ids {
        tesser::Api api;
        uint64_t serial = 18446744073709551613ull;
        int64_t offset = -9007199254740993;
        Ids() {
            auto& m = api.object("ids");
            m.value("serial", serial);
            m.value("offset", offset);
        }
    };
    SlowRig<Ids> r;
    r.open("/ids");
    auto enter = [&](const char* name, const char* shown, const char* typed) {
        // Between its buttons.
        lv_obj_t* box = r.screen.control(name);
        lv_obj_t* f = box ? lv_obj_get_child(box, 1) : nullptr;
        CHECK(f && lv_obj_check_type(f, &lv_textarea_class));
        if (!f) return;
        CHECK_EQ(std::string(lv_textarea_get_text(f)), std::string(shown));
        lv_textarea_set_text(f, typed);
        lv_obj_send_event(f, LV_EVENT_READY, nullptr);
        r.screen.run(100, r.each);
    };
    enter("Serial", "18446744073709551613", "18446744073709551615");
    CHECK(r.node.serial == 18446744073709551615ull);
    enter("Offset", "-9007199254740993", "-9007199254740995");
    CHECK(r.node.offset == -9007199254740995);
}

// ---- Values asked about, the screen's clock, charts in time -----------------

namespace {

// A page of values with ui.confirm, a "$now" button and charts.
struct AskNode {
    tesser::Api api;
    bool power = false;
    int speed = 0, count = 3, writes = 0;
    char name[9] = "lamp";
    int64_t clock = 0;
    double temp = 20;
    double drive = 0;
    int drives = 0;
    struct Source {
        std::string name;
        bool on = false;
    };
    std::vector<Source> sources{{"Sun", false}, {"Moon", false}};

    AskNode() {
        auto& a = api.object("ask");
        a.value("power", power).ui("confirm", "Switch it?");
        a.value("speed", [this] { return speed; }, [this](int v) { speed = v; writes++; })
            .range(-100, 100)
            .ui("confirm", "Turn it?");
        a.value("count", count).ui("confirm", "Change it?");
        a.value("name", name).ui("confirm", "Rename it?");
        api.object("jog").value("drive", [this] { return drive; }, [this](double v) { drive = v; drives++; })
            .range(-1, 1)
            .ui("keepalive", 200)
            .ui("confirm", "Drive it?");
        api.object("lists").list("sources", sources, [](tesser::Object& o, Source& s) {
            o.value("name", s.name);
            o.value("on", s.on).ui("confirm", "Switch the source?");
        }).key("name");
        auto& c = api.object("clock");
        c.action("set", [this](int64_t ms) { clock = ms; }).ui("value", "$now");
        auto& g = api.object("graph");
        g.value("temp", temp).readOnly().watch().ui("widget", "chart").ui("history", 12);
    }
};

struct AskRig {
    AskNode node;
    tesser::LocalClient client{node.api};
    lcd::Screen screen{320, 480};
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    explicit AskRig(const char* path, bool encoder = false) {
        if (encoder) ui.input(screen.encoder());
        ui.begin("/");
        screen.run(200, each);
        ui.open(path);
        screen.run(300, each);
    }
    void answer(const char* button) {
        screen.tap(screen.label(button), each);
        screen.run(300, each);
    }
};

}  // namespace

TEST(lcd_value_confirm_asks_first) {
    AskRig r("/ask");
    lv_obj_t* sw = r.screen.control("Power");
    CHECK(sw && lv_obj_check_type(sw, &lv_switch_class));
    if (!sw) return;
    r.screen.tap(sw, r.each);
    r.screen.run(300, r.each);
    CHECK(!r.node.power);
    CHECK(r.screen.label("Switch it?") != nullptr);
    r.answer("Cancel");
    CHECK(!r.node.power);
    CHECK(!lv_obj_has_state(sw, LV_STATE_CHECKED));  // the device's value again
    r.screen.tap(sw, r.each);
    r.answer("OK");
    CHECK(r.node.power);
    CHECK(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

TEST(lcd_slider_confirm_asks_once_when_let_go) {
    AskRig r("/ask");
    lv_obj_t* slider = r.screen.control("Speed");
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (!slider) return;
    lv_area_t a;
    lv_obj_get_coords(slider, &a);
    int32_t y = (a.y1 + a.y2) / 2, mid = (a.x1 + a.x2) / 2;
    for (int32_t x = mid; x < mid + 60; x += 10) {
        r.screen.press(x, y);
        r.screen.run(150, r.each);  // past the throttle
    }
    CHECK_EQ(r.node.writes, 0);
    CHECK(r.screen.label("Turn it?") == nullptr);
    r.screen.release();
    r.screen.run(100, r.each);
    CHECK(r.screen.label("Turn it?") != nullptr);
    CHECK_EQ(r.node.writes, 0);
    r.answer("Cancel");
    CHECK_EQ(r.node.writes, 0);
    CHECK_EQ(lv_slider_get_value(slider), 0);
    r.screen.tap(slider, r.each, 0.75f, 0.5f);
    r.answer("OK");
    CHECK_EQ(r.node.writes, 1);
    CHECK(r.node.speed > 40 && r.node.speed < 60);
}

TEST(lcd_number_and_text_confirm) {
    AskRig r("/ask");
    lv_obj_t* l = r.screen.label("Count");
    lv_obj_t* box = l ? lv_obj_get_child(lv_obj_get_parent(l), 1) : nullptr;
    CHECK(box != nullptr);
    if (!box) return;
    r.screen.tap(lv_obj_get_child(box, -1), r.each);
    CHECK(r.screen.label("Change it?") != nullptr);
    r.answer("Cancel");
    CHECK_EQ(r.node.count, 3);
    CHECK_EQ(std::string(lv_textarea_get_text(lv_obj_get_child(box, 1))), "3");
    r.screen.tap(lv_obj_get_child(box, -1), r.each);
    r.answer("OK");
    CHECK_EQ(r.node.count, 4);
    lv_obj_t* ta = r.screen.control("Name");
    CHECK(ta && lv_obj_check_type(ta, &lv_textarea_class));
    if (!ta) return;
    r.screen.tap(ta, r.each);
    lv_textarea_set_text(ta, "porch");
    lv_obj_send_event(ta, LV_EVENT_READY, nullptr);
    r.screen.run(200, r.each);
    CHECK_EQ(std::string(r.node.name), "lamp");
    r.answer("OK");
    CHECK_EQ(std::string(r.node.name), "porch");
}

TEST(lcd_encoder_slider_confirm) {
    AskRig r("/ask", true);
    lv_obj_t* slider = r.screen.control("Speed");
    for (int i = 0; i < 20 && lv_group_get_focused(r.ui.group()) != slider; i++) r.screen.turn(1, r.each);
    CHECK(slider && lv_group_get_focused(r.ui.group()) == slider);
    r.screen.push(r.each);  // edit
    CHECK(lv_group_get_editing(r.ui.group()));
    r.screen.turn(3, r.each);
    r.screen.run(300, r.each);
    CHECK_EQ(r.node.writes, 0);
    r.ui.escape();  // not sent: the device's value again
    r.screen.run(100, r.each);
    CHECK_EQ(lv_slider_get_value(slider), 0);
    r.screen.push(r.each);
    r.screen.turn(3, r.each);
    r.screen.push(r.each);  // a press asks
    CHECK(r.screen.label("Turn it?") != nullptr);
    r.ui.escape();  // as Cancel
    r.screen.run(100, r.each);
    CHECK(r.screen.label("Turn it?") == nullptr);
    CHECK_EQ(lv_slider_get_value(slider), 0);
    CHECK_EQ(r.node.writes, 0);
}

TEST(lcd_list_switch_confirm) {
    AskRig r("/lists");
    auto sw = [&] {
        lv_obj_t* sun = r.screen.label("Sun");
        lv_obj_t* row = sun ? lv_obj_get_parent(sun) : nullptr;
        for (uint32_t i = 0; row && i < lv_obj_get_child_count(row); i++) {
            lv_obj_t* c = lv_obj_get_child(row, static_cast<int32_t>(i));
            if (lv_obj_check_type(c, &lv_switch_class)) return c;
        }
        return static_cast<lv_obj_t*>(nullptr);
    };
    CHECK(sw() != nullptr);
    if (!sw()) return;
    r.screen.tap(sw(), r.each);
    r.screen.run(200, r.each);
    CHECK(!r.node.sources[0].on);
    CHECK(r.screen.label("Switch the source?") != nullptr);
    r.answer("Cancel");
    CHECK(!r.node.sources[0].on);
    CHECK(sw() && !lv_obj_has_state(sw(), LV_STATE_CHECKED));
    r.screen.tap(sw(), r.each);
    r.answer("OK");
    CHECK(r.node.sources[0].on);
}

// What is on screen isn't kept alive before its question is answered.
TEST(lcd_keepalive_waits_for_confirm) {
    AskRig r("/jog");
    lv_obj_t* l = r.screen.label("Drive");
    lv_obj_t* slider = l ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(l)), 1) : nullptr;
    CHECK(slider && lv_obj_check_type(slider, &lv_slider_class));
    if (!slider) return;
    r.screen.tap(slider, r.each, 0.75f, 0.5f);
    r.screen.run(1000, r.each);
    CHECK_EQ(r.node.drives, 0);
    r.answer("OK");
    r.screen.run(1000, r.each);
    CHECK(r.node.drives >= 4);
}

TEST(lcd_now_sends_the_clock) {
    AskRig r("/clock");
    r.screen.tap(r.screen.label("Set"), r.each);
    r.screen.run(200, r.each);
    int64_t now = static_cast<int64_t>(time(nullptr)) * 1000;
    CHECK(r.node.clock > now - 10000 && r.node.clock < now + 10000);
}

TEST(lcd_chart_spans_its_seconds) {
    AskRig r("/graph");
    lv_obj_t* chart = r.screen.control("Temp");
    CHECK(chart && lv_obj_check_type(chart, &lv_chart_class));
    if (!chart) return;
    CHECK_EQ(lv_chart_get_point_count(chart), 120u);  // 12 s, 100 ms each
    if (lv_chart_get_point_count(chart) != 120) return;
    lv_chart_series_t* s = lv_chart_get_series_next(chart, nullptr);
    auto drawn = [&] {
        int n = 0;
        for (uint32_t i = 0; i < 120; i++) n += lv_chart_get_series_y_array(chart, s)[i] != LV_CHART_POINT_NONE;
        return n;
    };
    int before = drawn();
    r.screen.run(3000, r.each);  // nothing changes: the line goes on
    CHECK(abs(drawn() - before - 30) <= 1);
    // A quarter of the span at one value, the next at another.
    r.node.temp = 30;
    r.screen.run(3000, r.each);
    int hot = 0;
    for (uint32_t i = 0; i < 120; i++) hot += lv_chart_get_series_y_array(chart, s)[i] == 3000;
    CHECK(hot >= 26 && hot <= 32);
}

// ---- Ranges that follow another value (ui.bounds) ---------------------------

namespace {

struct BoundsNode {
    tesser::Api api;
    double speed = 0, limit = 120, far = 200, sent = 0;
    int level = 0;
    BoundsNode() {
        auto& m = api.object("motor");
        m.value("speed", speed).range(-1000, 1000).step(0.1).ui("bounds", "limit").watch();
        m.value("limit", limit).ui("hidden").watch();
        // Its ceiling is on another page.
        m.value("level", level).range(0, 255).ui("bounds", "/config/far").watch();
        m.action("turn", [this](double v) { sent = v; }).range(-1000, 1000).ui("bounds", "limit");
        api.object("config").value("far", far).watch();
    }
};

}  // namespace

TEST(lcd_bounds_follow_a_value) {
    BoundsNode n;
    tesser::LocalClient client(n.api);
    lcd::Screen screen(320, 480);
    tesserui::LvglUi ui(client, screen.display());
    std::function<void()> each = [&] {
        n.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(200, each);
    ui.open("/motor");
    screen.run(400, each);
    lv_obj_t* speed = screen.control("Speed");
    lv_obj_t* level = screen.control("Level");
    CHECK(speed && lv_obj_check_type(speed, &lv_slider_class));
    CHECK(level && lv_obj_check_type(level, &lv_slider_class));
    if (!speed || !level) return;
    // -1000..1000 with 120 is -120..120, 0..255 with 200 is 0..200.
    CHECK_EQ(lv_slider_get_max_value(speed), -lv_slider_get_min_value(speed));
    CHECK_EQ(lv_slider_get_min_value(level), 0);
    CHECK_EQ(lv_slider_get_max_value(level), 200);
    screen.tap(speed, each, 0.75f, 0.5f);
    screen.run(300, each);
    CHECK(n.speed > 50 && n.speed < 70);
    screen.tap(level, each, 0.5f, 0.5f);
    screen.run(300, each);
    CHECK(n.level > 90 && n.level < 110);
    // It moves with the limit, whoever sets it; the value stays.
    double was = n.speed;
    int32_t at = lv_slider_get_value(speed);
    n.limit = 480;
    n.far = 100;
    screen.run(400, each);
    CHECK_EQ(lv_slider_get_value(speed), at);
    CHECK_EQ(n.speed, was);
    CHECK_EQ(lv_slider_get_max_value(level), 100);
    screen.tap(speed, each, 0.75f, 0.5f);
    screen.run(300, each);
    CHECK(n.speed > 200 && n.speed < 280);
    // A limit of 0 leaves nothing to choose.
    n.limit = 0;
    n.speed = 0;
    screen.run(400, each);
    screen.tap(speed, each, 0.9f, 0.5f);
    screen.run(300, each);
    CHECK_EQ(n.speed, 0.0);
}

// The same in a view (section 8), whose page doesn't show the limit.
TEST(lcd_bounds_in_a_view) {
    BoundsNode n;
    tesserui::Views views(n.api);
    views.page("panel", "Panel").node("/motor/speed");
    tesser::LocalClient client(n.api);
    lcd::Screen screen;
    tesserui::LvglUi ui(client, screen.display());
    std::function<void()> each = [&] {
        n.api.poll(lv_tick_get());
        ui.loop();
    };
    ui.begin("/");
    screen.run(400, each);
    ui.open("/_ui/panel");
    screen.run(600, each);
    lv_obj_t* speed = screen.control("Speed");
    CHECK(speed && lv_obj_check_type(speed, &lv_slider_class));
    if (!speed) return;
    screen.tap(speed, each, 0.75f, 0.5f);
    screen.run(300, each);
    CHECK(n.speed > 50 && n.speed < 70);
}

int main(int argc, char** argv) { return check::run(argc > 1 ? argv[1] : nullptr) ? 1 : 0; }

namespace {

// TesserKIT's saved networks, forms added from a scan, and its time zone.
struct Net {
    std::string ssid, password, channel;
    int priority = 5;
    bool fixed = false;
    std::string ip;
};
void describe(tesser::Object& o, Net& n) {
    o.ui("form");
    o.value("ssid", n.ssid).label("Network");
    o.value("password", n.password).secret();
    o.value("channel", n.channel);  // a scan's is a number: not taken
    o.value("priority", n.priority).readOnly();
    auto& s = o.object("static").label("Static IP");
    s.value("enabled", n.fixed).label("Fixed");
    s.value("ip", n.ip).label("Address").ui("visibleWhen", "enabled=true");
}

struct WifiRig : RichRig {
    std::vector<Net> nets{{"home", "hunter2", "", 1, false, ""}};
    std::string tz = "<+01>-1<+02>,M3.5.0,M10.5.0/3";  // as the web writes it
    int scans = 0;
    bool fails = false;

    WifiRig() {
        auto& w = node.api.object("wifi");
        w.list("networks", nets).key("ssid").maxSize(3).label("Saved").ui("suggest", "scan");
        w.action("scan", [this](tesser::Call& call) {
            scans++;
            tesser::Pending p = call.defer();
            if (fails) {
                p.fail(tesser::Status::Busy, "no radio");
                return;
            }
            p.replyWith([](tesser::JsonWriter& j) {
                const struct {
                    const char* ssid;
                    int rssi;
                    bool secure;
                } rows[] = {{"home", -48, true}, {"lab", -60, true}, {"", -65, true}, {"cafe", -71, false}};
                j.beginArray();
                for (const auto& r : rows) {
                    j.beginObject();
                    j.key("ssid");
                    j.string(r.ssid);
                    j.key("rssi");
                    j.integer(r.rssi);
                    j.key("channel");
                    j.integer(6);
                    j.key("secure");
                    j.boolean(r.secure);
                    j.endObject();
                }
                j.endArray();
            });
        }).label("Scan");
        node.api.object("clock").value("tz", tz).label("Time zone").ui("widget", "timezone");
        ui.begin("/");
        screen.run(200, each);
    }
    std::string detail(const char* name) {
        lv_obj_t* l = screen.label(name);
        return l ? lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(l), 1)) : "(none)";
    }
};

}  // namespace

// A network picked from a scan (ui.suggest): a draft with its name, written
// once, whole, on Save.
TEST(lcd_suggestions_fill_a_draft) {
    WifiRig r;
    r.open("/wifi");
    r.tap("Scan");
    CHECK_EQ(r.scans, 1);
    CHECK_EQ(r.detail("home"), "-48 dBm  " LV_SYMBOL_OK);
    CHECK_EQ(r.detail("lab"), "-60 dBm");
    CHECK_EQ(r.detail("cafe"), "-71 dBm \xE2\x80\xA2 open");
    CHECK(r.screen.label("") == nullptr);  // a hidden network has no name to pick
    r.tap("lab");
    lv_obj_t* name = r.screen.control("Network");
    CHECK(name && lv_obj_check_type(name, &lv_textarea_class));
    if (!name) return;
    CHECK_EQ(std::string(lv_textarea_get_text(name)), "lab");
    CHECK_EQ(std::string(lv_textarea_get_text(textareaOf(r.screen.control("Channel")))), "");
    CHECK(r.screen.label("Priority") == nullptr);  // nothing to type in a readout
    // The draft's own values decide what shows.
    CHECK(r.screen.label("Address") == nullptr);
    r.screen.tap(r.screen.control("Fixed"), r.each);
    r.screen.run(200, r.each);
    CHECK(r.screen.label("Address") != nullptr);
    lv_obj_t* l = r.screen.label("Password");
    CHECK(l != nullptr);
    if (l) r.type(textareaOf(lv_obj_get_parent(lv_obj_get_parent(l))), "secret99");
    CHECK_EQ(r.nets.size(), static_cast<size_t>(1));  // not yet
    r.tap("Save");
    CHECK_EQ(r.nets.size(), static_cast<size_t>(2));
    if (r.nets.size() == 2) {
        CHECK_EQ(r.nets[0].password, "hunter2");  // the other kept whole
        CHECK_EQ(r.nets[1].ssid, "lab");
        CHECK_EQ(r.nets[1].password, "secret99");
        CHECK(r.nets[1].fixed);
        CHECK_EQ(r.nets[1].priority, 5);
    }
    CHECK_EQ(r.ui.current(), "/wifi");
    CHECK(r.screen.label("lab") != nullptr);
}

// Back from a draft: what the scan found, without another; one the list has
// opens as it is.
TEST(lcd_suggestions_are_kept) {
    WifiRig r;
    r.open("/wifi");
    r.tap("Scan");
    r.tap("cafe");
    r.ui.back();
    r.screen.run(300, r.each);
    CHECK_EQ(r.scans, 1);
    CHECK_EQ(r.nets.size(), static_cast<size_t>(1));
    r.tap("home");
    CHECK_EQ(r.ui.current(), "/wifi/networks/home");
    CHECK(r.screen.label("Priority") != nullptr);
    r.ui.back();
    r.screen.run(300, r.each);
    r.tap(LV_SYMBOL_REFRESH " Scan");
    CHECK_EQ(r.scans, 2);
    CHECK(r.screen.label("lab") != nullptr);
}

TEST(lcd_suggestions_refused) {
    WifiRig r;
    r.fails = true;
    r.open("/wifi");
    r.tap("Scan");
    CHECK(r.screen.label("no radio") != nullptr);
    r.fails = false;
    r.tap("Retry");
    CHECK(r.screen.label("lab") != nullptr);
}

// Add on a list of forms: a draft too, whose key is asked for; one the list
// has is patched, and a refusal keeps the draft.
TEST(lcd_form_elements_are_added_through_a_draft) {
    WifiRig r;
    r.open("/wifi");
    r.tap(LV_SYMBOL_PLUS " Add");
    r.tap("Save");
    CHECK(r.screen.label("Network: enter a value first") != nullptr);
    CHECK_EQ(r.nets.size(), static_cast<size_t>(1));
    r.type(r.screen.control("Network"), "home");
    r.screen.tap(r.screen.control("Fixed"), r.each);
    r.screen.run(200, r.each);
    r.nets.push_back({"attic", "", "", 1, false, ""});  // since the page was drawn
    r.tap("Save");
    CHECK_EQ(r.nets.size(), static_cast<size_t>(2));
    CHECK(r.nets[0].fixed);
    CHECK_EQ(r.nets[0].password, "hunter2");
    CHECK_EQ(r.nets[1].ssid, "attic");
    // Past its size: refused, still there to change.
    r.tap(LV_SYMBOL_PLUS " Add");
    r.type(r.screen.control("Network"), "new");
    r.nets.push_back({"cellar", "", "", 1, false, ""});
    r.tap("Save");
    CHECK_EQ(r.nets.size(), static_cast<size_t>(3));
    CHECK_EQ(r.nets[2].ssid, "cellar");
    lv_obj_t* name = r.screen.control("Network");
    CHECK(name && lv_obj_check_type(name, &lv_textarea_class) && std::string(lv_textarea_get_text(name)) == "new");
}

// A time zone by its cities, whatever its names in the device's string.
TEST(lcd_timezone) {
    WifiRig r;
    r.open("/clock");
    lv_obj_t* c = r.screen.control("Time zone");
    CHECK(c && lv_obj_check_type(c, &lv_dropdown_class));
    if (!c) return;
    char chosen[64];
    lv_dropdown_get_selected_str(c, chosen, sizeof(chosen));
    CHECK_EQ(std::string(chosen), "+1 Paris, Berlin, Madrid");
    CHECK(lv_dropdown_get_text(c) == nullptr);
    lv_dropdown_set_selected(c, static_cast<uint32_t>(lv_dropdown_get_option_index(c, "+5:45 Kathmandu")));
    lv_obj_send_event(c, LV_EVENT_VALUE_CHANGED, nullptr);
    r.screen.run(300, r.each);
    CHECK_EQ(r.tz, "<+0545>-5:45");
    // One the table hasn't: as it is.
    r.tz = "XYZ-7:20";
    r.ui.back();
    r.screen.run(300, r.each);
    r.open("/clock");
    c = r.screen.control("Time zone");
    CHECK(c && lv_dropdown_get_text(c) && std::string(lv_dropdown_get_text(c)) == "XYZ-7:20");
}

namespace {

// A node with actions of its own (ui.placement "node"), one behind a
// condition, on a screen of any width.
struct ActsRig {
    Secure node;
    int restarts = 0, blinks = 0;
    bool idle = true;
    lcd::Screen screen;
    tesser::LocalClient client{node.api};
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        node.api.poll(lv_tick_get());
        ui.loop();
    };
    ActsRig(int32_t w, int32_t h) : screen(w, h) {
        auto& sys = node.api.object("sys");
        sys.value("idle", idle);
        sys.action("restart", [this] { restarts++; }).ui("confirm", "Restart?").ui("placement", "node");
        sys.object("board").action("identify", [this] { blinks++; }).ui("placement", "node").ui("enabledWhen", "/sys/idle=true");
        sys.action("other", [] {});
        client.setAccess(tesser::Access::User);
        ui.begin("/");
        screen.run(300, each);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (!l) printf("  no label \"%s\"\n", text);
        if (l) screen.tap(l, each);
        screen.run(400, each);
    }
};

}  // namespace

// The node's menu, from any page: its node-wide actions, with their question
// and their conditions; back to the page after.
TEST(lcd_node_menu) {
    ActsRig r(320, 240);
    r.ui.open("/settings");
    r.screen.run(400, r.each);
    CHECK(r.screen.label("user") != nullptr);  // room for the account too
    r.tap(LV_SYMBOL_BARS);
    CHECK(r.screen.label("Other") == nullptr);
    CHECK(r.screen.label("Sign in") == nullptr);
    r.tap("Restart");
    CHECK_EQ(r.restarts, 0);
    r.tap("OK");
    CHECK_EQ(r.restarts, 1);
    r.tap("Identify");
    CHECK_EQ(r.blinks, 1);
    tesser::LocalClient other(r.node.api);
    other.set("/sys/idle", "false");
    other.process();
    r.screen.run(400, r.each);
    r.tap("Identify");  // its condition is on a value of another page
    CHECK_EQ(r.blinks, 1);
    r.tap(LV_SYMBOL_BARS);  // again: closed
    CHECK_EQ(r.ui.current(), "/settings");
}

// A narrow screen: the account is in the menu, and the title has its room on
// one line.
TEST(lcd_node_menu_narrow) {
    ActsRig r(135, 240);
    r.ui.open("/settings");
    r.screen.run(400, r.each);
    CHECK(r.screen.label("user") == nullptr);
    lv_obj_t* title = r.screen.label(LV_SYMBOL_LEFT);
    title = title ? lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(title)), 1) : nullptr;
    CHECK(title && lv_obj_check_type(title, &lv_label_class));
    if (title) {
        CHECK(lv_obj_get_width(title) >= 50);
        CHECK(lv_obj_get_height(title) <= 24);
    }
    r.tap(LV_SYMBOL_BARS);
    CHECK(r.screen.label("Restart") != nullptr);
    r.tap("Signed in: user");
    CHECK(r.screen.control("Password") != nullptr);
}

namespace {

struct Rank {
    char name[12] = "";
    int weight = 0;
};
void describe(tesser::Object& o, Rank& r) {
    o.value("name", r.name).doc("What it is called.");
    o.value("weight", r.weight);
}

// Icons, styles, descriptions, and lists whose order means something.
struct LooksRig {
    tesser::Api api;
    bool on = false;
    int level = 3, go = 0, busyWrites = 0;
    int speed = 5;
    std::string notice = "No admin account";
    std::vector<Rank> ranks{{"alpha", 1}, {"beta", 2}, {"gamma", 3}};
    int gains[3] = {10, 20, 30};
    lcd::Screen screen;
    tesser::LocalClient client{api};
    tesserui::LvglUi ui{client, screen.display()};
    std::function<void()> each = [this] {
        api.poll(lv_tick_get());
        ui.loop();
    };
    explicit LooksRig(int32_t w = 320, int32_t h = 480) : screen(w, h) {
        auto& p = api.object("page").label("Page").doc("What this page is for.").ui("icon", "bulb");
        p.value("on", on).label("On").doc("Turns it on.").ui("icon", "power");
        p.value("level", level).label("Level");
        p.value("notice", notice).label("Notice").readOnly().ui("style", "warning");
        p.value("odd", level).label("Odd").ui("icon", "no-such-icon");
        api.object("long").value("on", on).label("On").doc(
            "How the driver holds its position once it has arrived: with the current it runs with, or a lower one, which "
            "keeps the motor cool. A motor that carries a load needs enough to hold it. The change is taken at the next "
            "move, and the driver measures its coils again before it.");
        p.action("plain", [this] { go++; }).label("Plain");
        p.action("start", [this] { go++; }).label("Start").ui("style", "primary").ui("icon", "play");
        p.action("wipe", [this] { go++; }).label("Wipe").ui("style", "danger");
        p.action("skip", [this] { go++; }).label("Skip").ui("style", "quiet");
        p.object("sub").label("Sub").doc("A card's own words.").value("speed", speed).label("Speed");
        p.object("fold").label("Fold").doc("Behind a heading.").ui("collapsed").value("speed", speed).label("Slow");
        auto& l = api.object("lists").label("Lists");
        l.list("ranks", ranks).key("name").label("Ranks").ui("reorder");
        l.array("gains", gains).label("Gains").doc("One for each stage.").ui("reorder");
        l.list("still", ranks).label("Still").ui("reorder");  // indexed: it doesn't move
        ui.begin("/");
        screen.run(300, each);
    }
    void open(const char* path) {
        ui.open(path);
        screen.run(400, each);
    }
    void tap(const char* text) {
        lv_obj_t* l = screen.label(text);
        CHECK(l != nullptr);
        if (!l) printf("  no label \"%s\"\n", text);
        if (l) screen.tap(l, each);
        screen.run(400, each);
    }
    // The buttons beside the place of an element in its list.
    lv_obj_t* mover(const char* place, bool down) {
        lv_obj_t* l = screen.label(place);
        CHECK(l != nullptr);
        if (!l) printf("  no place \"%s\"\n", place);
        return l ? lv_obj_get_child(lv_obj_get_parent(l), down ? 2 : 0) : nullptr;
    }
    std::string order() const {
        std::string s;
        for (const Rank& r : ranks) s += r.name[0];
        return s;
    }
};

// The icon beside a label: a label of one character of the icon font.
std::string iconBy(lv_obj_t* label) {
    if (!label || lv_obj_get_index(label) < 1) return "";
    lv_obj_t* i = lv_obj_get_child(lv_obj_get_parent(label), lv_obj_get_index(label) - 1);
    std::string t = lv_obj_check_type(i, &lv_label_class) ? lv_label_get_text(i) : "";
    return t.size() == 3 && t[0] == '\xEE' ? t : "";
}

bool underlined(lv_obj_t* l) { return l && lv_obj_get_style_text_decor(l, LV_PART_MAIN) == LV_TEXT_DECOR_UNDERLINE; }

}  // namespace

TEST(lcd_icons) {
    LooksRig r;
    CHECK(!iconBy(r.screen.label("Page")).empty());   // a menu entry's
    CHECK(iconBy(r.screen.label("Lists")).empty());
    r.open("/page");
    std::string power = iconBy(r.screen.label("On")), play = iconBy(r.screen.label("Start"));
    CHECK(!power.empty() && !play.empty() && power != play);
    CHECK(iconBy(r.screen.label("Odd")).empty());  // a name nobody knows
    CHECK(!iconBy(r.screen.label("Notice")).empty());  // an alert, unless it has its own
    // The glyph is drawn: its font has it.
    lv_obj_t* on = r.screen.label("On");
    lv_obj_t* icon = on ? lv_obj_get_child(lv_obj_get_parent(on), 0) : nullptr;
    CHECK(icon && lv_obj_get_width(icon) == 16 && lv_obj_get_height(icon) == 16);
}

TEST(lcd_button_styles) {
    LooksRig r;
    r.open("/page");
    auto of = [&](const char* t) {
        lv_obj_t* l = r.screen.label(t);
        return l ? lv_obj_get_parent(l) : nullptr;
    };
    lv_obj_t *plain = of("Plain"), *start = of("Start"), *wipe = of("Wipe"), *skip = of("Skip");
    CHECK(plain && start && wipe && skip);
    if (!plain || !start || !wipe || !skip) return;
    auto color = [](lv_obj_t* o) { return lv_obj_get_style_bg_color(o, LV_PART_MAIN); };
    CHECK(lv_color_eq(color(start), lv_palette_main(LV_PALETTE_BLUE)));
    CHECK(lv_color_eq(color(wipe), lv_palette_main(LV_PALETTE_RED)));
    CHECK(!lv_color_eq(color(plain), color(start)) && !lv_color_eq(color(plain), color(wipe)));
    CHECK_EQ(static_cast<int>(lv_obj_get_style_bg_opa(skip, LV_PART_MAIN)), 0);
    CHECK_EQ(static_cast<int>(lv_obj_get_style_bg_opa(plain, LV_PART_MAIN)), 255);
    r.tap("Skip");
    CHECK_EQ(r.go, 1);
}

TEST(lcd_warning_stands_out) {
    LooksRig r;
    r.open("/page");
    lv_obj_t* n = r.screen.label("Notice");
    CHECK(n && r.screen.label("No admin account"));
    if (!n) return;
    lv_obj_t* box = lv_obj_get_parent(n);
    CHECK(lv_color_eq(lv_obj_get_style_bg_color(box, LV_PART_MAIN), lv_palette_main(LV_PALETTE_AMBER)));
    CHECK(lv_obj_get_style_bg_opa(box, LV_PART_MAIN) > 0);
    // A long one goes under its label, inside its box.
    r.notice = "Nobody can sign in as an administrator before one is created here.";
    r.ui.back();
    r.screen.run(300, r.each);
    r.open("/page");
    lv_obj_t* v = r.screen.label(r.notice.c_str());
    lv_obj_t* l = r.screen.label("Notice");
    CHECK(v && l && lv_obj_get_parent(v) != nullptr);
    if (v && l) {
        lv_area_t a, b;
        lv_obj_get_coords(v, &a);
        lv_obj_get_coords(l, &b);
        if (getenv("LCD_SHOT")) r.screen.png(getenv("LCD_SHOT"));
        CHECK(a.x2 <= 320 && lv_obj_get_height(v) > 20);
    }
}

// A label with a description is underlined, and tells it when tapped.
TEST(lcd_descriptions) {
    LooksRig r;
    r.open("/page");
    CHECK(underlined(r.screen.label("On")));
    CHECK(!underlined(r.screen.label("Level")));
    r.tap("On");
    CHECK(r.screen.label("Turns it on.") != nullptr);
    CHECK(!r.on);
    r.tap("Close");
    CHECK(r.screen.label("Turns it on.") == nullptr);
    r.tap("Level");
    CHECK(r.screen.label("Close") == nullptr);
    r.tap("Page");  // the title's
    CHECK(r.screen.label("What this page is for.") != nullptr);
    r.ui.escape();
    r.screen.run(100, r.each);
    CHECK_EQ(r.ui.current(), "/page");
    r.tap("Sub");
    CHECK(r.screen.label("A card's own words.") != nullptr);
    r.tap("Close");
    // A heading that opens and closes has a line for its own.
    r.tap(LV_SYMBOL_RIGHT " Fold");
    r.tap("About");
    CHECK(r.screen.label("Behind a heading.") != nullptr);
    r.tap("Close");
    // The next page's title has nothing to tell.
    r.open("/lists");
    CHECK(!underlined(r.screen.label("Lists")));
    r.tap("Gains");  // a list's card
    CHECK(r.screen.label("One for each stage.") != nullptr);
    r.tap("Close");
    // An element's: from its list's schema.
    r.tap("beta");
    CHECK(underlined(r.screen.label("Name")));
    r.tap("Name");
    CHECK(r.screen.label("What it is called.") != nullptr);
}

// A long one scrolls above its button, which stays on the screen.
TEST(lcd_long_description) {
    for (int32_t w : {135, 240, 320}) {
        LooksRig r(w, w == 135 ? 240 : w == 240 ? 135 : 240);
        r.open("/long");
        r.tap("On");
        lv_obj_t* close = r.screen.label("Close");
        CHECK(close != nullptr);
        if (!close) return;
        if (getenv("LCD_SHOT")) r.screen.png(std::string(getenv("LCD_SHOT")) + std::to_string(w) + ".png");
        lv_area_t a;
        lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(close))), &a);  // the box
        CHECK(a.x1 >= 0 && a.x2 < w && a.y1 >= 0 && a.y2 < lv_display_get_vertical_resolution(r.screen.display()));
        r.tap("Close");
        CHECK(r.screen.label("Close") == nullptr);
    }
}

TEST(lcd_list_reorder_keyed) {
    LooksRig r;
    r.open("/lists");
    r.tap("beta");
    lv_obj_t* up = r.mover("2 of 3", false);
    if (!up) return;
    if (getenv("LCD_SHOT")) r.screen.png(getenv("LCD_SHOT"));
    r.screen.tap(up, r.each);
    r.screen.run(500, r.each);
    CHECK_EQ(r.order(), "bag");
    CHECK_EQ(r.ranks[0].weight, 2);  // the element moved whole
    up = r.mover("1 of 3", false);
    CHECK(up && lv_obj_has_state(up, LV_STATE_DISABLED));
    CHECK_EQ(r.ui.current(), "/lists/ranks/beta");
    for (const char* at : {"1 of 3", "2 of 3"}) {
        if (lv_obj_t* down = r.mover(at, true)) r.screen.tap(down, r.each);
        r.screen.run(500, r.each);
    }
    CHECK_EQ(r.order(), "agb");
    lv_obj_t* down = r.mover("3 of 3", true);
    CHECK(down && lv_obj_has_state(down, LV_STATE_DISABLED));
    // Moved by another client: its place follows.
    tesser::LocalClient other(r.api);
    other.set("/lists/ranks", R"([{"name":"beta"},{"name":"alpha"},{"name":"gamma"}])");
    other.process();
    r.screen.run(500, r.each);
    CHECK(r.screen.label("1 of 3") != nullptr);
}

TEST(lcd_list_reorder_array) {
    LooksRig r;
    r.open("/lists/gains/1");
    r.ui.back();
    r.screen.run(300, r.each);
    r.open("/lists");
    r.tap("20");
    lv_obj_t* down = r.mover("2 of 3", true);
    if (!down) return;
    r.screen.tap(down, r.each);
    r.screen.run(500, r.each);
    CHECK_EQ(r.gains[1], 30);
    CHECK_EQ(r.gains[2], 20);
    CHECK_EQ(r.ui.current(), "/lists/gains/2");  // the page followed its value
    CHECK(r.screen.label("Lists 3") != nullptr);
    CHECK(r.screen.label("3 of 3") != nullptr);
    lv_obj_t* f = r.screen.control("Value");
    CHECK(f != nullptr);
    // What is edited now is the moved one.
    lv_obj_t* minus = f ? r.screen.label(LV_SYMBOL_MINUS) : nullptr;
    if (minus) r.screen.tap(minus, r.each);
    r.screen.run(400, r.each);
    CHECK(minus && r.gains[2] == 19 && r.gains[1] == 30);
}

TEST(lcd_indexed_list_keeps_its_order) {
    LooksRig r;
    r.open("/lists/still");
    r.tap("beta");
    CHECK(r.screen.label("Name") != nullptr);
    CHECK(r.screen.label("2 of 3") == nullptr);
}

// Signing out, when the application can: asked first, then the level again.
TEST(lcd_sign_out) {
    SecureRig r;
    std::string out;
    r.ui.onSignOut([&](const std::string& node, const std::string&) {
        out = node;
        r.client.setAccess(tesser::Access::Public);
    });
    r.open("/settings");
    auto tap = [&](const char* t) {
        lv_obj_t* l = r.screen.label(t);
        CHECK(l != nullptr);
        if (l) r.screen.tap(l, r.each);
        r.screen.run(500, r.each);
    };
    tap("user");
    CHECK(r.screen.label("Sign out?") != nullptr);
    tap("Cancel");
    CHECK_EQ(out, "");
    CHECK(r.screen.label("user") != nullptr);
    tap("user");
    tap("OK");
    CHECK_EQ(out, "/");
    CHECK(r.screen.label("Sign in") != nullptr);
    CHECK_EQ(r.ui.current(), "/settings");
    tap("Sign in");  // the login again
    CHECK(r.screen.control("Password") != nullptr);
}

// A view of several nodes: one goes offline and comes back.
TEST(lcd_view_follows_its_nodes) {
    Gateway g;
    g.tap("Overview");
    lv_obj_t* sw = g.screen.control("porch-lamp");
    lv_obj_t* temperature = g.screen.label("Temperature");
    CHECK(sw && temperature);
    if (!sw || !temperature) return;
    auto opa = [](lv_obj_t* o) { return static_cast<int>(lv_obj_get_style_opa(lv_obj_get_parent(o), LV_PART_MAIN)); };
    CHECK_EQ(opa(sw), 255);
    g.demo.hear("porch-lamp", false);
    g.screen.run(1500, g.each);
    CHECK(lv_obj_has_state(sw, LV_STATE_DISABLED));
    CHECK(opa(sw) < 200);
    lv_obj_scroll_to_view_recursive(sw, LV_ANIM_OFF);
    if (getenv("LCD_SHOT")) g.screen.png(getenv("LCD_SHOT"));
    CHECK_EQ(opa(temperature), 255);  // this node's stay
    CHECK(g.screen.label("porch-lamp is offline") != nullptr);
    g.demo.hear("porch-lamp", true);
    g.screen.run(1500, g.each);
    CHECK(g.screen.control("porch-lamp") == sw);  // the same row
    CHECK(!lv_obj_has_state(sw, LV_STATE_DISABLED));
    CHECK_EQ(opa(sw), 255);
    bool was = g.demo.porch.on;
    lv_obj_scroll_to_view_recursive(sw, LV_ANIM_OFF);
    g.screen.tap(sw, g.each);
    g.screen.run(400, g.each);
    CHECK_EQ(g.demo.porch.on, !was);
}

// One that was off when the view was drawn: drawn again, where it was.
TEST(lcd_view_draws_a_node_that_comes_back) {
    Gateway g;
    g.demo.hear("porch-lamp", false);
    g.screen.run(1500, g.each);
    g.tap("Overview");
    g.screen.run(1500, g.each);
    lv_obj_t* gone = g.screen.label("porch-lamp: unavailable");
    lv_obj_t* sw = g.screen.control("porch-lamp");
    CHECK(gone != nullptr || (sw && lv_obj_has_state(sw, LV_STATE_DISABLED)));
    lv_obj_t* content = lv_obj_get_child(lv_screen_active(), 1);  // under the header
    lv_obj_scroll_to_y(content, 60, LV_ANIM_OFF);
    g.demo.hear("porch-lamp", true);
    g.screen.run(3000, g.each);
    CHECK(g.screen.label("porch-lamp: unavailable") == nullptr);
    sw = g.screen.control("porch-lamp");
    CHECK(sw && !lv_obj_has_state(sw, LV_STATE_DISABLED));
    CHECK_EQ(lv_obj_get_scroll_y(content), 60);
}
