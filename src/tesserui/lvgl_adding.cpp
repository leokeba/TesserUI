// Adding to a list through a page (section 4): the elements an action
// suggests (ui.suggest: a Wi-Fi scan's networks), and a new element's draft,
// which the list gets whole: nothing is stored half typed.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

constexpr size_t kMostFound = 32;

// All of an element's fields in one draft: no form of its own, no page to
// open; what can't be typed (readouts, lists, buttons) isn't shown.
void flatten(std::vector<Item>& items) {
    for (Item& i : items) {
        if (i.kind == ItemKind::Section) {
            i.form = i.tabs = i.lazy = false;
            if (i.level > 2) i.level = 2;
            flatten(i.items);
            flatten(i.advancedItems);
            if (!anyShown(i.items) && !anyShown(i.advancedItems)) i.hidden = true;
        } else if (i.kind != ItemKind::Leaf || !i.editable || i.isAction() || i.widget == Widget::List ||
                   i.widget == Widget::Table || i.widget == Widget::File) {
            i.hidden = true;
        }
    }
}

// The fields of `row` an element has too, by name and type.
void adopt(JsonObjectConst row, JsonObjectConst schema, JsonObject out) {
    for (JsonPairConst kv : row) {
        JsonObjectConst c = schema["children"][kv.key()];
        JsonVariantConst v = kv.value();
        if (!c["writable"].as<bool>() || v.isNull() || v.is<JsonObjectConst>() || v.is<JsonArrayConst>()) continue;
        std::string_view type = c["type"] | "";
        bool number = type == "integer" || type == "number", boolean = type == "boolean";
        if (number ? v.is<double>() : boolean ? v.is<bool>() : v.is<const char*>()) out[kv.key()] = v;
    }
}

}  // namespace

// The action is called once: coming back from a draft shows what it found.
void LvglUi::showSuggestions() {
    const Route& r = route_.back();
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    // The list first, to mark what it has.
    auto call = [this, alive, gen] {
        const Route& at = route_.back();
        if (!at.given.empty()) {
            JsonDocument found;
            deserializeJson(found, at.given.c_str());
            drawSuggestions(found.as<JsonArrayConst>());
            return;
        }
        bool sent = client_.set(at.suggest.view(), "null", [this, alive, gen](Status s, JsonVariantConst body) {
            if (alive.expired() || gen != gen_) return;
            if (s != Status::Ok) {
                failed("", s, body);
                return;
            }
            connection(true);
            Route& here = route_.back();
            JsonDocument found;
            JsonArray rows = found.to<JsonArray>();
            for (JsonObjectConst row : body.as<JsonArrayConst>()) {
                const char* name = row[here.id];
                if (!name || !*name || rows.size() == kMostFound) continue;
                JsonObject o = rows.add<JsonObject>();
                for (JsonPairConst kv : row) {
                    if (!kv.value().is<JsonObjectConst>() && !kv.value().is<JsonArrayConst>()) o[kv.key()] = kv.value();
                }
            }
            here.given = jsonOf(found.as<JsonVariantConst>());
            drawSuggestions(rows);
        });
        if (!sent) failed("", Status::Internal, JsonVariantConst());
    };
    lv_obj_clean(content_);
    message(r.given.empty() ? "Looking..." : "Loading...", false);
    bool sent = client_.get(r.list, [this, alive, gen, call](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        if (s == Status::Ok) listValue_.set(body);  // unread: none marked
        call();
    });
    if (!sent) call();
}

void LvglUi::drawSuggestions(JsonArrayConst found) {
    loading_ = false;
    lv_obj_clean(content_);
    const Route& r = route_.back();
    if (found.size() == 0) message("Nothing found", false);
    for (JsonObjectConst e : found) {
        if (tesser::freeHeap() < kBuildReserve) break;
        std::string name = e[r.id];
        bool saved = false;
        for (JsonVariantConst x : listValue_.as<JsonArrayConst>()) {
            const char* key = r.keyField.empty() ? nullptr : x[r.keyField].as<const char*>();
            if (key && name == key) saved = true;
        }
        lv_obj_t* line = row(content_, false);
        lv_obj_add_style(line, &listRowStyle_, 0);
        lv_obj_set_clickable(line, true);
        // On a small screen the signal goes under the name, as a link's summary.
        lv_obj_t* texts = m_.compact ? row(line, true) : line;
        if (m_.compact) {
            lv_obj_set_flex_grow(texts, 1);
            lv_obj_set_style_pad_row(texts, 0, 0);
            lv_obj_set_clickable(texts, false);
            lv_obj_set_flex_align(texts, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        }
        lv_obj_t* title = label(texts, name, !m_.compact);
        lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(title, lv_font_get_line_height(font_));  // a long name ends in dots
        if (m_.compact) lv_obj_set_width(title, LV_PCT(100));
        std::string detail;
        if (e["rssi"].is<int>()) detail = std::to_string(e["rssi"].as<int>()) + " dBm";
        // The font has no lock: a network without a password says so.
        if (e["secure"].is<bool>() && !e["secure"].as<bool>()) detail += detail.empty() ? "open" : " \xE2\x80\xA2 open";
        if (saved) detail += detail.empty() ? LV_SYMBOL_OK : "  " LV_SYMBOL_OK;
        lv_obj_t* d = label(texts, detail, false);
        lv_obj_set_style_text_opa(d, LV_OPA_70, 0);
        lv_obj_t* chevron = lv_label_create(line);
        setLabel(chevron, LV_SYMBOL_RIGHT);

        auto b = std::make_unique<Bound>();
        b->ui = this;
        b->index = bound_.size();
        b->widget = Widget::Link;
        b->control = line;
        b->target = Route::to(r.list + "/" + (saved ? name : "+"), r.root);
        b->target.list = r.list;
        b->target.keyField = r.keyField;
        b->target.above = r.above;
        b->target.title = name;
        if (saved) {
            b->target.id = name;
        } else {
            b->target.fresh = true;
            b->target.given = jsonOf(e);
        }
        lv_obj_add_event_cb(line, onEvent, LV_EVENT_CLICKED, b.get());
        focusable(line);
        bound_.push_back(std::move(b));
    }
    lv_obj_t* again = lv_button_create(content_);
    lv_obj_set_width(again, LV_PCT(100));
    lv_obj_t* l = lv_label_create(again);
    setLabel(l, LV_SYMBOL_REFRESH " " + r.title);
    lv_obj_center(l);
    lv_obj_add_event_cb(
        again,
        [](lv_event_t* e) {
            LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
            ui->route_.back().given.clear();
            ui->requestShow();
        },
        LV_EVENT_CLICKED, this);
    focusable(again);
    focus_.first();
    watchNode();
}

// The page is built already, from the elements' schema. Its values are the
// draft: what was suggested, then what is typed.
void LvglUi::drawFresh() {
    JsonDocument given;
    if (!route_.back().given.empty()) deserializeJson(given, route_.back().given.c_str());
    adopt(given.as<JsonObjectConst>(), elementSchema_.as<JsonObjectConst>(), values_.to<JsonObject>());
    hasValues_ = true;
    loading_ = false;
    page_.hasKeys = false;
    page_.actions.clear();
    flatten(page_.cards);
    for (Item& c : page_.cards) c.form = false;

    Draft draft;
    draft.path = page_.path;
    draft.item = &page_.cards[0];
    drafts_.push_back(draft);
    drafting_ = 1;
    for (const Item& c : page_.cards) {
        if (c.hidden) continue;
        if (!roomFor(content_)) break;
        section(card(c), c);
    }
    drafting_ = 0;

    lv_obj_t* save = lv_button_create(content_);
    lv_obj_set_width(save, LV_PCT(100));
    lv_obj_t* l = lv_label_create(save);
    setLabel(l, "Save");
    lv_obj_center(l);
    lv_obj_add_event_cb(save, [](lv_event_t* e) { static_cast<LvglUi*>(lv_event_get_user_data(e))->saveFresh(); }, LV_EVENT_CLICKED, this);
    drafts_[0].apply = save;
    focusable(save);
    focus_.first();
    filled(0);
    syncAll();
    watchOutside();
    watchNode();
}

// The list is written once, with the new element whole. Its others are read
// first: written by their keys alone, or as {}, they stay as they are
// (TesserAPI section 4.4). A key the list has already: that element, patched.
void LvglUi::saveFresh() {
    const Route& r = route_.back();
    if (drafts_[0].busy || offlineRefused(r.title)) return;
    const char* key = r.keyField.empty() ? nullptr : values_[r.keyField].as<const char*>();
    if (!r.keyField.empty() && (!key || !*key)) {
        const char* name = elementSchema_["children"][r.keyField]["label"];
        toast((name ? std::string(name) : model::humanize(r.keyField)) + ": enter a value first");
        return;
    }
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    auto busy = [this](bool on) {
        drafts_[0].busy = on;
        Widgets::able(drafts_[0].apply, !on);
    };
    busy(true);
    auto done = [this, alive, gen, busy](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        if (s != Status::Ok) {
            busy(false);
            error(route_.back().title, s, body);  // the draft stays
            return;
        }
        connection(true);
        // Back to the list, past the suggestions it came from.
        std::string list = route_.back().list;
        while (route_.size() > 1 && route_.back().list == list && (route_.back().fresh || !route_.back().suggest.empty())) {
            route_.pop_back();
        }
        requestShow();
    };
    bool sent = client_.get(r.list, [this, alive, gen, done](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        JsonArrayConst elements = body.as<JsonArrayConst>();
        if (s != Status::Ok || elements.isNull()) {
            done(s == Status::Ok ? Status::Internal : s, body);
            return;
        }
        const Route& at = route_.back();
        JsonDocument out;
        JsonArray all = out.to<JsonArray>();
        const char* mine = at.keyField.empty() ? nullptr : values_[at.keyField].as<const char*>();
        bool known = false;
        for (JsonVariantConst e : elements) {
            const char* key = mine ? e[at.keyField].as<const char*>() : nullptr;
            if (key && strcmp(key, mine) == 0) {
                all.add(values_);
                known = true;
                continue;
            }
            JsonObject kept = all.add<JsonObject>();
            if (!at.keyField.empty()) kept[at.keyField] = e[at.keyField];
        }
        if (!known) all.add(values_);
        // Written whole: one cut short would remove the last ones.
        if (out.overflowed() || values_.overflowed()) {
            done(Status::Busy, JsonVariantConst());
            return;
        }
        if (!client_.set(at.list, jsonOf(out.as<JsonVariantConst>()), done)) done(Status::Internal, JsonVariantConst());
    });
    if (!sent) done(Status::Internal, JsonVariantConst());
}

}  // namespace tesserui

#endif
