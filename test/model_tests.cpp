// The LVGL renderer's model (src/tesserui/model.h) against the golden models
// of fixtures/ (docs/DESIGN.md section 11): what the web renderer's model
// gives for each fixture, less the fields this one doesn't keep.
#include <stdio.h>

#include <string>

#include <ArduinoJson.h>

#include "check.h"
#include "tesserui/model.h"

using namespace tesserui::model;

namespace {

std::string readFile(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

std::string fixturePath(const char* name) { return std::string(TESSERUI_FIXTURES_DIR) + "/" + name; }

void conditions(JsonObject o, const char* key, const std::vector<Condition>& conds) {
    if (conds.empty()) return;
    JsonArray a = o[key].to<JsonArray>();
    for (const Condition& c : conds) {
        JsonObject x = a.add<JsonObject>();
        x["path"] = c.path;
        x["equal"] = c.equal;
        x["literal"] = c.literal;
    }
}

void write(JsonObject o, const Item& i);

void items(JsonObject o, const char* key, const std::vector<Item>& list) {
    JsonArray a = o[key].to<JsonArray>();
    for (const Item& i : list) write(a.add<JsonObject>(), i);
}

// The model as model.ts writes it, under its keys and presence rules.
void write(JsonObject o, const Item& i) {
    o["name"] = i.name;
    o["path"] = i.path;
    o["label"] = i.label;
    o["advanced"] = i.advanced;
    o["hidden"] = i.hidden;
    if (i.described) o["described"] = true;
    if (!i.icon.empty()) o["icon"] = i.icon;
    if (i.access != Access::None) o["access"] = toString(i.access);
    conditions(o, "visibleWhen", i.visibleWhen);
    conditions(o, "enabledWhen", i.enabledWhen);
    switch (i.kind) {
        case ItemKind::Section:
            o["kind"] = "section";
            o["level"] = i.level;
            items(o, "items", i.items);
            items(o, "advancedItems", i.advancedItems);
            o["lazy"] = i.lazy;
            o["tabs"] = i.tabs;
            o["inline"] = i.inlined;
            o["collapsed"] = i.collapsed;
            o["form"] = i.form;
            return;
        case ItemKind::Link:
            o["kind"] = "link";
            o["remote"] = i.remote;
            o["online"] = i.online;
            if (!i.summary.empty()) o["summary"] = i.summary;
            return;
        case ItemKind::Text:
            o["kind"] = "text";
            return;
        case ItemKind::Leaf:
            break;
    }
    o["kind"] = "leaf";
    o["widget"] = i.widget == Widget::Element ? i.element.c_str() : toString(i.widget);
    o["type"] = toString(i.type);
    o["editable"] = i.editable;
    if (i.hasMin) o["min"] = i.min;
    if (i.hasMax) o["max"] = i.max;
    if (!i.bounds.empty()) o["bounds"] = i.bounds;
    if (i.hasStep) o["step"] = i.step;
    if (i.precision >= 0) o["precision"] = i.precision;
    if (i.maxLength) o["maxLength"] = i.maxLength;
    if (!i.unit.empty()) o["unit"] = i.unit;
    if (!i.format.empty()) o["format"] = i.format;
    if (!i.labels.empty()) {
        JsonObject l = o["labels"].to<JsonObject>();
        for (const auto& x : i.labels) l[x.value] = x.label;
    }
    if (!i.placeholder.empty()) o["placeholder"] = i.placeholder;
    if (!i.confirm.empty()) o["confirm"] = i.confirm;
    if (!i.style.empty()) o["style"] = i.style;
    if (!i.returns.empty()) o["returns"] = i.returns;
    if (!i.value.empty()) {
        JsonDocument v;
        deserializeJson(v, i.value.c_str());
        o["value"] = v.as<JsonVariantConst>();
    }
    if (i.hasOptions) {
        JsonArray a = o["options"].to<JsonArray>();
        for (const Option& opt : i.options) {
            JsonObject x = a.add<JsonObject>();
            x["value"] = opt.value;
            x["label"] = opt.label;
        }
    }
    if (i.secret) o["secret"] = true;
    if (i.keepalive) o["keepalive"] = i.keepalive;
    if (i.hasField) o["field"] = toString(i.field);
    if (i.isAction() && i.widget != Widget::Element) {
        o["deferred"] = i.deferred;
        o["submit"] = i.submit;
    }
    if (i.type == NodeType::Object && i.isAction() && i.value.empty()) items(o, "params", i.params);
    if (i.toast != Toast::None) o["toast"] = toString(i.toast);
    if (i.history) o["history"] = i.history;
    if (i.hasColumns) items(o, "columns", i.columns);
    if (i.maxSize) o["maxSize"] = i.maxSize;
    if (i.schemaType == NodeType::Array) o["fixed"] = i.fixed;
    if (i.reorder) o["reorder"] = true;
    if (!i.key.empty()) o["key"] = i.key;
    if (!i.suggest.empty()) o["suggest"] = i.suggest;
    if (!i.suggests.empty()) o["suggests"] = i.suggests;
    if (!i.optionsFrom.empty()) o["optionsFrom"] = i.optionsFrom;
    if (!i.optionsValue.empty()) o["optionsValue"] = i.optionsValue;
}

void write(JsonObject o, const Page& p) {
    o["path"] = p.path;
    o["label"] = p.label;
    if (p.described) o["described"] = true;
    JsonArray cards = o["cards"].to<JsonArray>();
    for (const Item& c : p.cards) write(cards.add<JsonObject>(), c);
    JsonArray actions = o["actions"].to<JsonArray>();
    for (const Item& a : p.actions) write(actions.add<JsonObject>(), a);
    if (p.depth < 0) {
        o["depth"] = nullptr;
    } else {
        o["depth"] = p.depth;
    }
    if (p.hasKeys) o["keys"] = p.keys;
}

void write(JsonArray a, const std::vector<MenuEntry>& entries) {
    for (const MenuEntry& e : entries) {
        JsonObject o = a.add<JsonObject>();
        o["label"] = e.label;
        if (!e.icon.empty()) o["icon"] = e.icon;
        if (!e.path.empty()) o["href"] = "#" + e.path;
        if (e.remote) o["online"] = e.online;
        if (!e.children.empty()) write(o["children"].to<JsonArray>(), e.children);
    }
}

// Fields of the web model this one doesn't keep: widgets it doesn't draw yet, access levels, and an
// object argument's field default (the web starts its form from it), later
// here.
const char* const kDropped[] = {"script", "readable", "contentType", "lines", "schemaHash", "files",
                                "default"};

void project(JsonVariant v) {
    if (v.is<JsonObject>()) {
        JsonObject o = v.as<JsonObject>();
        for (const char* k : kDropped) o.remove(k);
        // Help text is read when asked for: only that there is some.
        if (o["description"].is<const char*>()) {
            o.remove("description");
            o["described"] = true;
        }
        // A page's or a section's number of web columns (section 6.2); a
        // list's columns are its fields, compared.
        if (o["columns"].is<double>()) o.remove("columns");
        for (JsonPair kv : o) project(kv.value());
    } else if (v.is<JsonArray>()) {
        for (JsonVariant x : v.as<JsonArray>()) project(x);
    }
}

// The menu's view pages are viewEntries(), not buildMenu().
void dropViews(JsonArray menu) {
    for (size_t i = menu.size(); i-- > 0;) {
        const char* href = menu[i]["href"];
        if (href && (strstr(href, "#/v/") || strstr(href, "/_ui/"))) menu.remove(i);
    }
}

// Deep equality, object keys in any order; `why` says where they differ.
bool same(JsonVariantConst a, JsonVariantConst b, const std::string& at, std::string& why) {
    if (a.is<JsonObjectConst>() && b.is<JsonObjectConst>()) {
        JsonObjectConst x = a, y = b;
        for (JsonPairConst kv : x) {
            if (!y[kv.key()].isUnbound()) continue;
            why = at + "." + kv.key().c_str() + ": only in ours";
            return false;
        }
        for (JsonPairConst kv : y) {
            std::string sub = at + "." + kv.key().c_str();
            if (x[kv.key()].isUnbound()) {
                why = sub + ": only in the golden model";
                return false;
            }
            if (!same(x[kv.key()], kv.value(), sub, why)) return false;
        }
        return true;
    }
    if (a.is<JsonArrayConst>() && b.is<JsonArrayConst>()) {
        JsonArrayConst x = a, y = b;
        if (x.size() != y.size()) {
            why = at + ": " + std::to_string(x.size()) + " elements, golden " + std::to_string(y.size());
            return false;
        }
        for (size_t i = 0; i < x.size(); i++) {
            std::string sub = at + "[" + std::to_string(i) + "]";
            if (x[i]["path"].is<const char*>()) sub += "(" + std::string(x[i]["path"].as<const char*>()) + ")";
            if (!same(x[i], y[i], sub, why)) return false;
        }
        return true;
    }
    bool equal;
    if (a.is<double>() && b.is<double>()) {
        equal = a.as<double>() == b.as<double>();
    } else {
        std::string sa, sb;
        serializeJson(a, sa);
        serializeJson(b, sb);
        equal = sa == sb;
    }
    if (!equal) {
        std::string sa, sb;
        serializeJson(a, sa);
        serializeJson(b, sb);
        why = at + ": " + sa + ", golden " + sb;
    }
    return equal;
}

void golden(const char* name) {
    JsonDocument fixture, expected;
    DeserializationError err = deserializeJson(fixture, readFile(fixturePath((std::string(name) + ".json").c_str())),
                                               DeserializationOption::NestingLimit(64));
    if (err) check::fail(__FILE__, __LINE__, std::string(name) + ".json: " + err.c_str());
    err = deserializeJson(expected, readFile(fixturePath((std::string(name) + ".model.json").c_str())),
                          DeserializationOption::NestingLimit(64));
    if (err) check::fail(__FILE__, __LINE__, std::string(name) + ".model.json: " + err.c_str());
    JsonObjectConst schema = fixture["schema"];
    project(expected.as<JsonVariant>());
    // Views (section 8) are flattened here: compared by goldenViews().
    expected.remove("views");
    dropViews(expected["menu"]);

    JsonDocument ours;
    write(ours["page"].to<JsonObject>(), buildPage(schema, "/"));
    std::vector<MenuEntry> menu = buildMenu(schema, "/");
    write(ours["menu"].to<JsonArray>(), menu);
    JsonObject pages = ours["pages"].to<JsonObject>();
    for (JsonPairConst kv : expected["pages"].as<JsonObjectConst>()) {
        std::string path = kv.key().c_str();
        JsonObjectConst s = path == "/" ? schema : schemaAt(schema, path);
        write(pages[path].to<JsonObject>(), buildPage(s, path, "/", path == "/"));
    }
    std::string why;
    if (!same(ours.as<JsonVariantConst>(), expected.as<JsonVariantConst>(), "", why)) {
        check::fail(__FILE__, __LINE__, std::string(name) + why);
    }
}

}  // namespace

TEST(model_golden_testfw) { golden("testfw"); }
TEST(model_golden_demo) { golden("demo"); }
TEST(model_golden_motors) { golden("motors"); }

namespace {

// What a golden view shows, without its cards and rows: each item's model.
void viewItems(JsonArrayConst items, JsonArray out) {
    for (JsonObjectConst i : items) {
        if (i["item"].is<JsonObjectConst>()) out.add(i["item"]);
        if (i["items"].is<JsonArrayConst>()) viewItems(i["items"], out);
    }
}

// A view of the fixture built as the renderer does, part by part.
Page viewPage(JsonObjectConst schema, View& view, std::vector<std::string>& remotes) {
    Page page;
    page.path = "/";
    for (size_t i = 0; i < view.parts.size();) {
        const ViewPart& p = view.parts[i];
        JsonObjectConst s = schemaAt(schema, p.path);
        if (p.kind == ViewPart::Kind::Each) {
            expandEach(view, i, s, remotes);
            continue;
        }
        addViewPart(page, view, i++, s, "/");
    }
    return page;
}

JsonDocument parsed(const char* json) {
    JsonDocument d;
    CHECK(!deserializeJson(d, json));
    return d;
}

}  // namespace

// Red while true: a read-only boolean styled as a danger, no other value.
TEST(model_danger_lights) {
    JsonDocument d = parsed(R"({"type":"boolean","ui":{"style":"danger"}})");
    CHECK_EQ(buildLeaf("fault", "/fault", d.as<JsonObjectConst>(), "/").style, "danger");
    d["writable"] = true;
    CHECK_EQ(buildLeaf("fault", "/fault", d.as<JsonObjectConst>(), "/").style, "");
    d["writable"] = false;
    d["type"] = "string";
    CHECK_EQ(buildLeaf("fault", "/fault", d.as<JsonObjectConst>(), "/").style, "");
}

// The demo's overview: each item is the web model's, in the same order.
TEST(model_views_match_the_web) {
    JsonDocument fixture, golden;
    deserializeJson(fixture, readFile(fixturePath("demo.json")), DeserializationOption::NestingLimit(64));
    deserializeJson(golden, readFile(fixturePath("demo.model.json")), DeserializationOption::NestingLimit(64));
    project(golden.as<JsonVariant>());
    std::vector<MenuEntry> entries = viewEntries(fixture["views"], "/");
    CHECK_EQ(entries.size(), 3u);
    CHECK_EQ(entries[0].path, "/_ui/overview");
    CHECK_EQ(entries[0].label, "Overview");
    size_t compared = 0;
    for (JsonObjectConst v : golden["views"].as<JsonArrayConst>()) {
        View view;
        CHECK(readView(fixture["views"], "/", v["id"].as<const char*>(), view));
        std::vector<std::string> remotes;
        Page page = viewPage(fixture["schema"], view, remotes);
        JsonDocument want, ours;
        viewItems(v["items"], want.to<JsonArray>());
        JsonArray got = ours.to<JsonArray>();
        for (const Item& card : page.cards) {
            if (card.path != "/") {
                write(got.add<JsonObject>(), card);  // a subtree is its card
                continue;
            }
            for (const Item& i : card.items) {
                if (i.kind != ItemKind::Text) write(got.add<JsonObject>(), i);
            }
        }
        // The web leaves out the label of an element its card titles.
        for (JsonObject o : want.as<JsonArray>()) {
            if (o["label"] == "") o.remove("label");
        }
        for (size_t i = 0; i < got.size() && i < want.size(); i++) {
            if (want[i]["label"].isUnbound()) got[i].remove("label");
        }
        std::string why;
        if (!same(ours.as<JsonVariantConst>(), want.as<JsonVariantConst>(), v["id"].as<const char*>(), why)) {
            check::fail(__FILE__, __LINE__, why);
        }
        compared += want.size();
    }
    CHECK(compared >= 5u);
}

TEST(model_view_paths) {
    std::string node, id;
    CHECK(viewPath("/_ui/field", node, id));
    CHECK_EQ(node, "/");
    CHECK_EQ(id, "field");
    CHECK(viewPath("/peers/lamp/_ui/porch", node, id));
    CHECK_EQ(node, "/peers/lamp");
    CHECK(!viewPath("/_ui", node, id));
    CHECK(!viewPath("/sys/network", node, id));
}

// Cards, rows, text, hints over the schema's, and what can't be read.
TEST(model_view_cards) {
    JsonDocument schema = parsed(
        R"({"type":"object","children":{"a":{"type":"number","unit":"V"},"b":{"type":"integer","writable":true},
            "o":{"type":"object","label":"O","children":{"x":{"type":"number"}}},
            "p":{"type":"object","children":{"y":{"type":"boolean","writable":true}}}}})");
    JsonDocument ui = parsed(
        R"({"pages":[{"id":"mainPage","items":[
            {"row":[{"widget":"gauge","path":"/a","min":0,"max":12,"unit":"kV","label":"Volts"},{"node":"/b"}]},
            {"text":"Some **bold** text"},
            {"card":"Named","items":[{"node":"/o"}]},
            {"node":"/b"},
            {"card":"Mixed","items":[{"node":"/a"},{"node":"/p"},{"node":"/gone"}]},
            {"node":"/p","label":"Mine"}]}]})");
    View view;
    CHECK(!readView(ui.as<JsonObjectConst>(), "/", "other", view));
    CHECK(readView(ui.as<JsonObjectConst>(), "/", "mainPage", view));
    CHECK_EQ(view.label, "Main page");
    std::vector<std::string> remotes;
    Page page = viewPage(schema.as<JsonObjectConst>(), view, remotes);
    CHECK_EQ(page.cards.size(), 5u);
    if (page.cards.size() != 5) return;
    CHECK_EQ(page.cards[0].label, "");
    CHECK_EQ(page.cards[0].items.size(), 3u);
    const Item& gauge = page.cards[0].items[0];
    CHECK(gauge.widget == Widget::Gauge && gauge.hasMax && gauge.max == 12);
    CHECK_EQ(gauge.label, "Volts");
    CHECK(gauge.unit == "kV");
    CHECK(page.cards[0].items[2].kind == ItemKind::Text);
    CHECK_EQ(page.cards[0].items[2].label, "Some bold text");
    CHECK_EQ(page.cards[1].label, "Named");  // the subtree is the card
    CHECK_EQ(page.cards[1].path, "/o");
    CHECK_EQ(page.cards[2].items.size(), 1u);  // after a card, another one
    CHECK_EQ(page.cards[3].label, "Mixed");
    CHECK_EQ(page.cards[3].items.size(), 3u);
    CHECK_EQ(page.cards[3].items[1].level, 2);
    CHECK_EQ(page.cards[3].items[2].label, "Gone: unavailable");
    CHECK_EQ(page.cards[4].label, "Mine");
    std::vector<ViewSub> subs = viewSubs(view, remotes);
    CHECK_EQ(subs.size(), 1u);
    CHECK_EQ(subs[0].path, "/");
    CHECK_EQ(subs[0].keys, "a,b,o,p");
    CHECK_EQ(subs[0].depth, 2);
}

// A peer's view names its own paths; one subscription for each node shown.
TEST(model_view_nodes) {
    JsonDocument ui = parsed(R"({"pages":[{"id":"v","items":[{"each":"/peers","item":{"node":"$/lamp/on"}},{"node":"/lamp"}]}]})");
    View view;
    CHECK(readView(ui.as<JsonObjectConst>(), "/peers/far", "v", view));
    CHECK_EQ(view.parts[0].path, "/peers/far/peers");
    CHECK_EQ(view.parts[1].path, "/peers/far/lamp");

    CHECK(readView(ui.as<JsonObjectConst>(), "/", "v", view));
    JsonDocument peers = parsed(R"({"type":"object","children":{"p1":{"type":"remote","label":"One"},"p2":{"type":"remote"}}})");
    std::vector<std::string> remotes;
    expandEach(view, 0, peers.as<JsonObjectConst>(), remotes);
    CHECK_EQ(remotes.size(), 2u);
    CHECK_EQ(view.parts.size(), 3u);
    CHECK_EQ(view.parts[0].path, "/peers/p1/lamp/on");
    CHECK_EQ(view.parts[0].label, "One");
    CHECK_EQ(view.parts[1].label, "p2");
    JsonDocument on = parsed(R"({"type":"boolean","writable":true,"ui":{"visibleWhen":"../ready=true"}})");
    JsonDocument lamp = parsed(R"({"type":"object","children":{"on":{"type":"boolean"}}})");
    Page page;
    page.path = "/";
    addViewPart(page, view, 0, on.as<JsonObjectConst>(), "/peers/p1");
    addViewPart(page, view, 1, JsonObjectConst(), "/peers/p2");
    addViewPart(page, view, 2, lamp.as<JsonObjectConst>(), "/");
    std::vector<ViewSub> subs = viewSubs(view, remotes);
    CHECK_EQ(subs.size(), 2u);
    CHECK_EQ(subs[1].path, "/lamp");
    CHECK_EQ(subs[1].depth, 1);
}

TEST(model_humanize) {
    CHECK_EQ(humanize("brightnessMax"), "Brightness max");
    CHECK_EQ(humanize("pid_kp"), "Pid kp");
    CHECK_EQ(humanize("uptimeMs"), "Uptime ms");
    CHECK_EQ(humanize("HTTPPort"), "HTTP port");
    CHECK_EQ(humanize("ch1"), "Ch1");
    CHECK_EQ(humanize("tesser-f37c"), "Tesser f37c");
    CHECK_EQ(humanize(""), "");
}

// isUnder: a path is under a base when it is the base itself, is below it
// at a '/' boundary, or the base is the root; a shared name prefix is not
// enough ("/lampx" is not under "/lamp", and "/lam" is not under "/lamp").
TEST(model_isunder) {
    CHECK(isUnder("/lamp/on", "/lamp"));
    CHECK(isUnder("/lamp", "/lamp"));
    CHECK(isUnder("/x", "/"));
    CHECK(!isUnder("/lampx", "/lamp"));
    CHECK(!isUnder("/lam", "/lamp"));
}

// buildMenu: a ui.page object's sub-entries inherit the page's access.
// A child object with no access of its own under an "access":"admin"
// page must still carry Access::Admin.
TEST(model_menu_inherits_access) {
    JsonDocument d;
    JsonObject admin = d["children"].to<JsonObject>()["admin"].to<JsonObject>();
    admin["type"] = "object";
    admin["access"] = "admin";
    admin["ui"]["page"] = true;
    JsonObject settings = admin["children"].to<JsonObject>()["settings"].to<JsonObject>();
    settings["type"] = "object";
    settings["children"].to<JsonObject>()["mode"]["type"] = "string";
    std::vector<MenuEntry> menu = buildMenu(d.as<JsonObjectConst>(), "/");
    CHECK_EQ(menu.size(), size_t(1));
    CHECK_EQ(menu[0].path, "/admin");
    CHECK_EQ(menu[0].children.size(), size_t(1));
    CHECK_EQ(menu[0].children[0].path, "/admin/settings");
    CHECK_EQ(menu[0].children[0].access, Access::Admin);
}

TEST(model_decimals) {
    CHECK_EQ(decimalsOf(0.01), 2);
    CHECK_EQ(decimalsOf(5), 0);
    CHECK_EQ(decimalsOf(1e-7), 7);
    CHECK_EQ(decimalsOf(0.25), 2);
}

TEST(model_format) {
    JsonDocument d;
    deserializeJson(d, R"({"i":42,"f":12.5,"g":0.123456,"two":2.0,"big":18446744073709551615,"b":1536,"s":3725,"n":-1})");
    Item percent;
    percent.type = NodeType::Integer;
    percent.unit = "%";
    CHECK_EQ(formatValue(d["i"], percent), "42 %");
    Item celsius;
    celsius.type = NodeType::Number;
    celsius.unit = "\xC2\xB0" "C";
    celsius.precision = 1;
    CHECK_EQ(formatValue(d["f"], celsius), "12.5 \xC2\xB0" "C");
    Item plain;
    plain.type = NodeType::Number;
    CHECK_EQ(formatValue(d["g"], plain), "0.123");
    CHECK_EQ(formatValue(d["two"], plain), "2");
    CHECK_EQ(formatValue(d["missing"], plain), "\xE2\x80\x93");
    CHECK_EQ(formatValue(d["big"], plain), "18446744073709551615");
    Item bytes;
    bytes.unit = "B";
    CHECK_EQ(formatValue(d["b"], bytes), "1.5 KB");
    Item seconds;
    seconds.unit = "s";
    CHECK_EQ(formatValue(d["s"], seconds), "1 h 2 min");
    CHECK_EQ(formatDuration(59), "59 s");
    CHECK_EQ(formatDuration(90061), "1 d 1 h");
    CHECK_EQ(formatBytes(2031616), "1.94 MB");
    JsonDocument t;
    deserializeJson(t, R"({"zero":0,"empty":"","iso":"2026-10-20T09:30:00Z","epoch":1792687319})");
    Item instant;
    instant.format = "datetime";
    CHECK_EQ(formatValue(t["zero"], instant), "\xE2\x80\x94");
    CHECK_EQ(formatValue(t["empty"], instant), "\xE2\x80\x94");
    CHECK_EQ(formatValue(t["iso"], instant), "2026-10-20 09:30");
    CHECK_EQ(formatValue(t["epoch"], instant).size(), size_t(16));
}

TEST(model_printf) {
    JsonDocument d;
    deserializeJson(d, R"({"p":1013.4,"d":41.9,"e":12345,"s":"hi","u":-1,"g":0.5})");
    CHECK_EQ(printfValue("%.0f hPa", d["p"]), "1013 hPa");
    CHECK_EQ(printfValue("%d%%", d["d"]), "41%");
    CHECK_EQ(printfValue("%.2e", d["e"]), "1.23e+04");
    CHECK_EQ(printfValue("%s!", d["s"]), "hi!");
    CHECK_EQ(printfValue("%u", d["u"]), "4294967295");
    CHECK_EQ(printfValue("%g", d["g"]), "0.5");
}

TEST(model_bounds) {
    JsonDocument d;
    deserializeJson(d, R"({"type":"number","writable":true,"min":-1000,"max":1000,"ui":{"bounds":"limit"}})");
    Item speed = buildLeaf("speed", "/motors/1/speed", d.as<JsonObjectConst>(), "/motors/1", "/");
    CHECK_EQ(speed.bounds, "/motors/1/limit");

    deserializeJson(d, R"({"type":"number","writable":true,"min":0,"max":1,"ui":{"bounds":"../limit"}})");
    Item control = buildLeaf("speed", "/motors/1/control/speed", d.as<JsonObjectConst>(), "/motors/1/control", "/");
    CHECK_EQ(control.bounds, "/motors/1/limit");

    // An action's object argument: relative to the action's parent.
    deserializeJson(d, R"({"type":"action","arg":"object","ui":{"bounds":"limit"},"params":{"type":"object",
        "children":{"speed":{"type":"number","writable":true,"min":0,"max":1,"ui":{"bounds":"limit"}}}}})");
    Item action = buildLeaf("move", "/motors/1/move", d.as<JsonObjectConst>(), "/motors/1", "/");
    CHECK_EQ(action.params.size(), size_t(1));
    CHECK_EQ(action.params[0].bounds, "/motors/1/limit");
}

TEST(model_bounds_from) {
    auto from = [](const char* json, bool ranged, double lo, double hi) {
        JsonDocument d;
        deserializeJson(d, json);
        char out[64] = "no";
        if (boundsFrom(d.as<JsonVariantConst>(), ranged, lo, hi)) snprintf(out, sizeof(out), "%g..%g", lo, hi);
        return std::string(out);
    };
    CHECK_EQ(from("120", true, -1000, 1000), "-120..120");
    CHECK_EQ(from("200", true, 0, 255), "0..200");
    CHECK_EQ(from("-30", false, 0, 0), "-30..30");  // no range: symmetric
    CHECK_EQ(from("{\"min\":5,\"max\":2}", true, 0, 1), "2..5");
    CHECK_EQ(from("[1,3]", true, 0, 1), "1..3");
    CHECK_EQ(from("null", true, 0, 1), "no");
    CHECK_EQ(from("\"x\"", true, 0, 1), "no");
    CHECK_EQ(from("[1]", true, 0, 1), "no");
}

TEST(model_conditions) {
    CHECK_EQ(resolvePath("mode", "/config", "/"), "/config/mode");
    CHECK_EQ(resolvePath("../config/enabled", "/lamp", "/"), "/config/enabled");
    CHECK_EQ(resolvePath("../dhcp", "/config/network/deep", "/"), "/config/network/dhcp");
    CHECK_EQ(resolvePath("/config/mode", "/a/b", "/"), "/config/mode");
    CHECK_EQ(resolvePath("/config/mode", "/peers/p/a", "/peers/p"), "/peers/p/config/mode");

    JsonDocument d;
    deserializeJson(d, R"({"mode":"manual","enabled":true,"n":3,"x":null})");
    auto all = [&](const char* text) {
        for (const Condition& c : parseConditions(text, "/", "/")) {
            if (!holds(c, d[c.path.substr(1)])) return false;
        }
        return true;
    };
    CHECK(all("mode=manual"));
    CHECK(all("mode=\"manual\""));
    CHECK(!all("mode!=manual"));
    CHECK(all("enabled=true&n=3"));
    CHECK(!all("enabled=true&n!=3"));
    CHECK(all("/x=null"));
    CHECK(!all("missing=1"));
    CHECK(!all("missing!=1"));
}

// ui.optionsWhere: "<row field>=<path>", the path resolved from the field's parent.
TEST(model_options_where) {
    JsonDocument d;
    deserializeJson(d, R"({"type":"string","writable":true,"ui":{"options":"/wifi/accessPoints","optionsWhere":"ssid=ssid"}})");
    Item leaf = buildLeaf("bssid", "/wifi/networks/home/bssid", d.as<JsonObjectConst>(), "/wifi/networks/home");
    CHECK_EQ(leaf.optionsWhereField, "ssid");
    CHECK_EQ(leaf.optionsWherePath, "/wifi/networks/home/ssid");
    deserializeJson(d, R"({"type":"string","writable":true,"ui":{"options":"/wifi/accessPoints"}})");
    CHECK(buildLeaf("bssid", "/wifi/networks/home/bssid", d.as<JsonObjectConst>(), "/wifi/networks/home").optionsWhereField.empty());
}

// ui.options's empty choice (ui.placeholder, writable) and ui.optionsLabel:
// the same as the web renderer's model (DESIGN.md §5.2).
TEST(model_options_placeholder_and_label) {
    JsonDocument d;
    deserializeJson(d, R"({"type":"string","writable":true,"ui":{"options":"/wifi/accessPoints",)"
                       R"("placeholder":"any","optionsExtra":"Sun","optionsLabel":"ssid, channel, rssi"}})");
    Item leaf = buildLeaf("bssid", "/wifi/bssid", d.as<JsonObjectConst>(), "/wifi");
    CHECK_EQ(leaf.options.size(), size_t(2));
    CHECK_EQ(leaf.options[0].value, "");
    CHECK_EQ(leaf.options[0].label, "any");
    CHECK_EQ(leaf.options[1].value, "Sun");
    CHECK_EQ(leaf.optionsFrom, "/wifi/accessPoints");
    CHECK_EQ(leaf.optionsLabel.size(), size_t(3));
    CHECK_EQ(leaf.optionsLabel[1], "channel");

    // Read-only: no empty choice, the value can't be set to empty anyway.
    deserializeJson(d, R"({"type":"string","ui":{"options":"/x","placeholder":"any"}})");
    CHECK(buildLeaf("bssid", "/wifi/bssid", d.as<JsonObjectConst>(), "/wifi").options.empty());

    JsonDocument row, items;
    deserializeJson(row, R"({"ssid":"Home","channel":6,"rssi":-52,"hidden":""})");
    deserializeJson(items, R"({"type":"object","children":{"ssid":{"type":"string"},"channel":{"type":"integer"},)"
                           R"("rssi":{"type":"integer","unit":"dBm"},"hidden":{"type":"string"}}})");
    std::vector<std::string> fields = {"ssid", "channel", "rssi", "hidden", "missing"};
    CHECK_EQ(choiceLabel("3a:07:16:43:fd:24", row.as<JsonObjectConst>(), fields, items.as<JsonObjectConst>()),
             "3a:07:16:43:fd:24 | Home | 6 | -52 dBm");
    CHECK_EQ(choiceLabel("aa:bb", row.as<JsonObjectConst>(), {}, items.as<JsonObjectConst>()), "aa:bb");
}
