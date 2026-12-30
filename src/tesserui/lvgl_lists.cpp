// Lists, tables and arrays: one line per element (section 10.3).
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

// A list's rows are a few LVGL objects each, ~700 bytes of heap on an
// ESP32: a longer list beside other things is a row that opens it on its
// own page, which draws up to kPageRows (section 10.2).
constexpr size_t kInlineRows = 16;

constexpr size_t kPageRows = 64;

// An element's fields a client may write back: not read-only, not secret
// (those it couldn't read). What keeps an indexed list's moved elements.
void writableCopy(JsonVariantConst value, JsonObjectConst schema, JsonObject out) {
    for (JsonPairConst kv : schema["children"].as<JsonObjectConst>()) {
        JsonObjectConst c = kv.value();
        JsonVariantConst v = value[kv.key()];
        if (v.isUnbound()) continue;
        const char* type = c["type"];
        if (type && strcmp(type, "object") == 0) {
            writableCopy(v, c, out[kv.key()].to<JsonObject>());
        } else if (c["writable"].as<bool>() && !c["secret"].as<bool>()) {
            out[kv.key()] = v;
        }
    }
}

// Whether an element holds a secret, however deep.
bool holdsSecret(JsonObjectConst schema) {
    if (schema["secret"].as<bool>()) return true;
    if (JsonObjectConst items = schema["items"]; !items.isNull() && holdsSecret(items)) return true;
    for (JsonPairConst kv : schema["children"].as<JsonObjectConst>()) {
        if (holdsSecret(kv.value())) return true;
    }
    return false;
}

// The value at `rel` (a column's path, "" for the element itself) in an element.
JsonVariantConst at(JsonVariantConst v, std::string_view rel) {
    for (std::string_view s : segmentsOf(rel)) v = v[std::string(s)];
    return v;
}

}  // namespace

// One line per element (section 10.3): its name, a value, its first
// writable switch; tapping it opens the element as a page. Keyed lists add
// by key, others at the end.
void LvglUi::list(lv_obj_t* parent, const Item& item) {
    lv_obj_t* box = row(parent, true);
    if (!item.label.empty()) {
        lv_obj_t* h = label(box, item.label, false);
        helps(h, &item);
        lv_obj_set_style_text_opa(h, LV_OPA_80, 0);
    }
    Bound& b = bind(item, box);
    b.widget = item.widget;
    b.control = row(box, true);
    lv_obj_set_style_pad_row(b.control, 0, 0);
}

void LvglUi::rows(Bound& b, JsonVariantConst v) {
    const Item& item = *b.item;
    lv_obj_clean(b.control);
    b.rows.clear();
    JsonArrayConst a = v.as<JsonArrayConst>();
    if (item.path != page_.path && a.size() > kInlineRows) {
        lv_obj_t* r = row(b.control, false);
        lv_obj_add_style(r, &listRowStyle_, 0);
        lv_obj_set_clickable(r, true);
        label(r, "Show all " + std::to_string(a.size()), true);
        lv_obj_t* chevron = lv_label_create(r);
        setLabel(chevron, LV_SYMBOL_RIGHT);
        auto rr = std::make_unique<RowRef>();
        rr->ui = this;
        rr->list = b.index;
        rr->kind = RowRef::Page;
        lv_obj_add_event_cb(r, onRow, LV_EVENT_CLICKED, rr.get());
        b.rows.push_back(std::move(rr));
        focusable(r);
        return;
    }
    bool array = item.schemaType == NodeType::Array;
    const Item* nameCol = nullptr;
    const Item* switchCol = nullptr;
    const Item* markCol = nullptr;  // a boolean with an icon marks the line while true
    // Up to three short values after the name, as on the web: the element's
    // own (not nested), neither booleans nor secrets.
    std::vector<const Item*> sumCols;
    if (!array) {
        for (const Item& c : item.columns) {
            if (!switchCol && c.type == NodeType::Boolean && c.editable && item.editable) switchCol = &c;
            if (!item.key.empty() && c.path == item.key) nameCol = &c;
            if (!markCol && c.type == NodeType::Boolean && !c.icon.empty() && c.path.find('/') == std::string::npos) markCol = &c;
        }
        for (const Item& c : item.columns) {
            if (!nameCol && &c != switchCol && c.type != NodeType::Boolean && !c.secret) nameCol = &c;
        }
        for (const Item& c : item.columns) {
            if (sumCols.size() < 3 && &c != nameCol && c.type != NodeType::Boolean && !c.secret &&
                c.path.find('/') == std::string::npos) {
                sumCols.push_back(&c);
            }
        }
    }
    auto shown = [](JsonVariantConst x, const Item& col) {
        if (x.isNull() || x.isUnbound() || (x.is<const char*>() && !*x.as<const char*>())) return std::string();
        if (col.widget == Widget::Flags) {
            // Flags by the labels of the bits set.
            std::string t;
            uint32_t bits = x.as<uint32_t>();
            for (size_t i = 0; i < col.flagLabels.size() && i < 32; i++) {
                if (!(bits & (1u << i))) continue;
                if (!t.empty()) t += ' ';
                t += col.flagLabels[i];
            }
            return t;
        }
        std::string t = model::formatValue(x, col);
        const char* s = x.as<const char*>();
        for (const model::Option& o : col.options) {
            if (s && o.value == s) t = o.label;
        }
        return t;
    };
    size_t i = 0;
    for (JsonVariantConst e : a) {
        if (i == kPageRows || tesser::freeHeap() < kBuildReserve) break;
        std::string id = std::to_string(i);
        if (!item.key.empty() && e[item.key].is<const char*>()) id = e[item.key].as<const char*>();
        std::string name, summary;
        if (array) {
            name = std::to_string(i + 1);
            if (!item.columns.empty()) summary = shown(e, item.columns[0]);
        } else {
            if (nameCol) name = shown(at(e, nameCol->path), *nameCol);
            if (name.empty()) name = "#" + std::to_string(i + 1);
            for (const Item* c : sumCols) {
                std::string t = shown(at(e, c->path), *c);
                if (t.empty()) continue;
                if (!summary.empty()) summary += " \xE2\x80\xA2 ";  // a bullet: the font's
                summary += t;
            }
        }
        lv_obj_t* r = row(b.control, false);
        lv_obj_add_style(r, &listRowStyle_, 0);
        lv_obj_set_clickable(r, true);
        if (markCol && at(e, markCol->path).as<bool>()) icon(r, markCol->icon.view());
        label(r, name, true);
        if (!summary.empty()) {
            lv_obj_t* sl = label(r, summary, false);
            // Long values give way to the name: cut with dots.
            lv_obj_add_style(sl, &summaryStyle_, 0);
            lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
        }
        auto ref = [&](RowRef::Kind kind) {
            auto rr = std::make_unique<RowRef>();
            rr->ui = this;
            rr->list = b.index;
            rr->kind = kind;
            rr->id = id;
            rr->title = name;
            b.rows.push_back(std::move(rr));
            return b.rows.back().get();
        };
        if (switchCol) {
            lv_obj_t* sw = lv_switch_create(r);
            if (at(e, switchCol->path).as<bool>()) lv_obj_add_state(sw, LV_STATE_CHECKED);
            RowRef* rr = ref(RowRef::Switch);
            rr->path = item.path + "/" + id + "/" + switchCol->path;
            rr->item = switchCol;
            lv_obj_add_event_cb(sw, onRow, LV_EVENT_VALUE_CHANGED, rr);
        }
        lv_obj_t* chevron = lv_label_create(r);
        setLabel(chevron, LV_SYMBOL_RIGHT);
        lv_obj_add_event_cb(r, onRow, LV_EVENT_CLICKED, ref(RowRef::Open));
        focusable(r);
        i++;
    }
    if (a.size() == 0) {
        lv_obj_t* none = label(b.control, "None", false);
        lv_obj_set_style_text_opa(none, LV_OPA_50, 0);
    } else if (a.size() > i) {
        lv_obj_t* more = label(b.control, "and " + std::to_string(a.size() - i) + " more", false);
        lv_obj_set_style_text_opa(more, LV_OPA_50, 0);
    }
    bool canAdd = item.editable && !item.fixed && (!item.maxSize || a.size() < item.maxSize);
    lv_obj_t* r = nullptr;
    auto act = [&](RowRef::Kind kind, const std::string& t) {
        auto rr = std::make_unique<RowRef>();
        rr->ui = this;
        rr->list = b.index;
        rr->kind = kind;
        lv_obj_t* btn = button(r, t);
        lv_obj_add_event_cb(btn, onRow, LV_EVENT_CLICKED, rr.get());
        b.rows.push_back(std::move(rr));
        return btn;
    };
    auto line = [&] {
        r = row(b.control, false);
        lv_obj_set_style_pad_top(r, 4, 0);
    };
    // A keyed list's new element: its key first (section 4), unless it is
    // added through a draft, which has the key among its fields.
    bool named = !item.key.empty() && !item.elementForm;
    if (canAdd) {
        line();
        lv_obj_t* field = nullptr;
        if (named) {
            field = lv_textarea_create(r);
            lv_textarea_set_one_line(field, true);
            lv_obj_set_flex_grow(field, 1);
            lv_obj_set_style_pad_ver(field, m_.fieldPad, 0);
            std::string placeholder = "New " + model::humanize(item.key);
            lv_textarea_set_placeholder_text(field, fit(placeholder).c_str());
        }
        lv_obj_t* plus = act(RowRef::Add, named ? LV_SYMBOL_PLUS : LV_SYMBOL_PLUS " Add");
        if (!named) lv_obj_set_flex_grow(plus, 1);
        RowRef* add = b.rows.back().get();
        add->field = field;
        for (lv_event_code_t code : {LV_EVENT_CLICKED, LV_EVENT_FOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL}) {
            if (field) lv_obj_add_event_cb(field, onRow, code, add);
        }
        focusable(plus);
    }
    if (!item.suggest.empty() && !item.fixed) {
        // Beside Add; a full list's still open the elements it has.
        if (!r || named) line();
        std::string t = item.suggestLabel;
        if (t.empty()) t = model::humanize(item.suggest.view().substr(item.suggest.view().rfind('/') + 1));
        lv_obj_t* look = act(RowRef::Suggest, t);
        lv_obj_set_flex_grow(look, 1);
        focusable(look);
    }
}

struct LvglUi::Widgets::List {
    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        ui.rows(b, v);
        return true;
    }
};

const LvglUi::Widgets::Type LvglUi::Widgets::list = {nullptr, List::show, nullptr, nullptr, nullptr, ableInside};

void LvglUi::onRow(lv_event_t* e) {
    RowRef* r = static_cast<RowRef*>(lv_event_get_user_data(e));
    r->ui->rowEvent(*r, e);
}

void LvglUi::rowEvent(RowRef& r, lv_event_t* e) {
    Bound& b = *bound_[r.list];
    const Item& item = *b.item;
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t* target = lv_event_get_target_obj(e);
    switch (r.kind) {
        case RowRef::Switch: {
            std::string json = lv_obj_has_state(target, LV_STATE_CHECKED) ? "true" : "false";
            if (r.item->confirm.empty()) {
                send(r.path, json, item.label);
                return;
            }
            size_t index = r.list;  // the rows may be drawn again meanwhile
            ask(r.item->confirm, [this, index, path = r.path, json] { send(path, json, bound_[index]->item->label); },
                [this, index] { restore(*bound_[index]); });
            return;
        }
        case RowRef::Open: {
            Route next = Route::to(item.path + "/" + r.id, rootOf(item.path));
            next.list = item.path;
            next.keyField = item.key;
            next.id = r.id;
            next.scalar = item.schemaType == NodeType::Array;
            next.above = item.access;
            next.title = item.schemaType == NodeType::Array ? (item.label.empty() ? page_.label : item.label) + " " + r.title : r.title;
            route_.push_back(std::move(next));
            requestShow();
            return;
        }
        case RowRef::Page: {
            Route next = Route::to(item.path, rootOf(item.path));
            next.above = item.access;
            next.title = item.label.empty() ? model::humanize(item.path.substr(item.path.rfind('/') + 1)) : item.label;
            route_.push_back(std::move(next));
            requestShow();
            return;
        }
        case RowRef::Suggest: {
            Route next = Route::to(item.path, rootOf(item.path));
            next.list = item.path;
            next.keyField = item.key;
            next.suggest = item.suggest;
            // The rows' name: the key, or the elements' first field.
            next.id = !item.key.empty() ? std::string(item.key) : item.columns.empty() ? std::string() : item.columns[0].path;
            next.above = item.access;
            next.title = !item.suggestLabel.empty() ? std::string(item.suggestLabel) : item.label;
            route_.push_back(std::move(next));
            requestShow();
            return;
        }
        case RowRef::Add:
            if (item.elementForm) {
                Route next = Route::to(item.path + "/+", rootOf(item.path));
                next.list = item.path;
                next.keyField = item.key;
                next.fresh = true;
                next.above = item.access;
                next.title = "Add";
                route_.push_back(std::move(next));
                requestShow();
                return;
            }
            if (target == r.field) {
                if (code == LV_EVENT_FOCUSED) {
                    if (!focus_.editing(target) || typing_) return;
                    code = LV_EVENT_CLICKED;  // an encoder's press: edit mode
                }
                if (code == LV_EVENT_CLICKED) {
                    keyboard(b, r.field, false);  // the rows aren't redrawn while it is open
                    return;
                }
                std::string key = lv_textarea_get_text(r.field);
                hideKeyboard();
                if (code == LV_EVENT_READY && !key.empty()) addElement(b, key);
                return;
            }
            if (r.field) {
                std::string key = lv_textarea_get_text(r.field);
                if (key.empty()) {
                    toast("Name the new element first");
                    return;
                }
                hideKeyboard();
                addElement(b, key);
            } else {
                addElement(b, "");
            }
            return;
    }
}

// Lists are written whole (TesserAPI section 4.4): a keyed list's items are
// matched by key, so its keys alone keep the elements; an indexed list's
// items are patches, so {} keeps one as it is.
void LvglUi::addElement(Bound& b, const std::string& key) {
    const Item& item = *b.item;
    JsonArrayConst a = valueAt(item.path).as<JsonArrayConst>();
    JsonDocument out;
    JsonArray arr = out.to<JsonArray>();
    if (item.schemaType == NodeType::Array) {
        for (JsonVariantConst e : a) arr.add(e);
        const Item* col = item.columns.empty() ? nullptr : &item.columns[0];
        if (col && col->type == NodeType::String) {
            arr.add("");
        } else if (col && col->type == NodeType::Boolean) {
            arr.add(false);
        } else {
            double v = col && col->hasMin ? col->min : 0;
            if (col && col->hasMax && v > col->max) v = col->max;
            JsonDocument n;
            deserializeJson(n, numberJson(col ? *col : item, v));
            arr.add(n.as<JsonVariantConst>());
        }
    } else if (!item.key.empty()) {
        for (JsonVariantConst e : a) {
            const char* k = e[item.key];
            if (k && key == k) {
                toast(key + " already exists");
                return;
            }
            arr.add<JsonObject>()[item.key] = e[item.key];
        }
        arr.add<JsonObject>()[item.key] = key;
    } else {
        for (size_t i = 0; i <= a.size(); i++) arr.add<JsonObject>();
    }
    // Written whole: one cut short would remove the last ones.
    if (values_.overflowed() || out.overflowed()) {
        toast(item.label + ": out of memory");
        return;
    }
    std::string json;
    serializeJson(out, json);
    send(item.path, json, item.label);
}

void LvglUi::removeFooter() {
    lv_obj_t* r = row(content_, false);
    lv_obj_t* btn = button(r, LV_SYMBOL_TRASH " Remove", "danger");
    lv_obj_set_width(btn, LV_PCT(100));
    if (lastOnly()) {
        remove_ = btn;
        removeWhy_ = label(row(content_, false), "Only the last one can be removed", true);
        showPlace();
    }
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t* e) {
            LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
            ui->ask("Remove " + ui->route_.back().title + "?", [ui] { ui->removeElement(); });
        },
        LV_EVENT_CLICKED, this);
    focusable(btn);
}

// An indexed list's elements after a removed one move down a place, and their
// secrets, which can't be read, would stay behind for others to take: there,
// only the last one can be removed.
bool LvglUi::lastOnly() const {
    const Route& r = route_.back();
    return !r.scalar && r.keyField.empty() && holdsSecret(elementSchema_.as<JsonObjectConst>());
}

// Where the element is in its list: its size when it isn't there.
size_t LvglUi::placeOf(JsonArrayConst list) const {
    const Route& r = route_.back();
    if (r.keyField.empty()) return static_cast<size_t>(strtoul(r.id.c_str(), nullptr, 10));
    size_t i = 0;
    for (JsonVariantConst e : list) {
        const char* k = e[r.keyField];
        if (k && r.id == k) break;
        i++;
    }
    return i;
}

// Its place (ui.reorder), and a button to move it up and down.
void LvglUi::moveFooter() {
    lv_obj_t* r = row(content_, false);
    auto move = [this, r](const char* symbol) {
        lv_obj_t* b = button(r, symbol);
        lv_obj_set_size(b, m_.compact ? 40 : 64, m_.button);
        lv_obj_add_event_cb(
            b,
            [](lv_event_t* e) {
                LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
                ui->moveElement(lv_event_get_target_obj(e) == ui->moveDown_);
            },
            LV_EVENT_CLICKED, this);
        focusable(b);
        return b;
    };
    moveUp_ = move(LV_SYMBOL_UP);
    place_ = label(r, "", true);
    lv_obj_set_style_text_align(place_, LV_TEXT_ALIGN_CENTER, 0);
    moveDown_ = move(LV_SYMBOL_DOWN);
    showPlace();
}

void LvglUi::showPlace() {
    if (!place_ && !remove_) return;
    JsonArrayConst a = listValue_.as<JsonArrayConst>();
    size_t at = placeOf(a), n = a.size();
    if (remove_) {
        Widgets::able(remove_, at + 1 == n);
        lv_obj_set_hidden(removeWhy_, at + 1 >= n);
    }
    if (!place_) return;
    bool can = at < n && !moving_ && !offline_ && access_.allows(nodeRoot(), route_.back().above);
    if (at < n) setLabel(place_, std::to_string(at + 1) + " of " + std::to_string(n));
    Widgets::able(moveUp_, can && at > 0);
    Widgets::able(moveDown_, can && at + 1 < n);
}

// The list is written in its new order: a keyed one's keys, which keep the
// elements as they are, or an array's values.
void LvglUi::moveElement(bool down) {
    JsonArrayConst a = listValue_.as<JsonArrayConst>();
    const Route& r = route_.back();
    size_t at = placeOf(a), to = down ? at + 1 : at - 1;
    if (moving_ || at >= a.size() || to >= a.size() || listValue_.overflowed()) return;
    JsonDocument out;
    JsonArray order = out.to<JsonArray>();
    for (size_t i = 0; i < a.size(); i++) {
        JsonVariantConst e = a[i == at ? to : i == to ? at : i];
        if (r.scalar) {
            order.add(e);
        } else {
            order.add<JsonObject>()[r.keyField] = e[r.keyField];
        }
    }
    if (out.overflowed()) {
        toast(r.title + ": out of memory");
        return;
    }
    moving_ = true;
    showPlace();
    send(r.list, jsonOf(out.as<JsonVariantConst>()), r.title, [this, to] {
        moving_ = false;
        Route& now = route_.back();
        if (now.scalar) {
            // An array's element is its index: the page follows it there.
            now.id = std::to_string(to);
            now.path = now.list + "/" + now.id;
            size_t space = now.title.rfind(' ');
            now.title = now.title.substr(0, space == std::string::npos ? 0 : space + 1) + std::to_string(to + 1);
            page_.path = page_.cards[0].path = page_.cards[0].items[0].path = now.path;
            setTitle(now.title);
        }
        poll();  // the list as it is now
    });
}

void LvglUi::removeElement() {
    const Route& r = route_.back();
    JsonArrayConst a = listValue_.as<JsonArrayConst>();
    // The list is written whole: not one that isn't read yet, or was cut by
    // a lack of memory, which would remove the others too.
    if (!hasValues_ || a.isNull() || listValue_.overflowed()) {
        toast(r.title + ": the list isn't read yet");
        return;
    }
    JsonDocument out;
    JsonArray arr = out.to<JsonArray>();
    size_t index = static_cast<size_t>(strtoul(r.id.c_str(), nullptr, 10));
    if (index + 1 < a.size() && lastOnly()) return;  // others came after it since
    size_t i = 0;
    for (JsonVariantConst e : a) {
        if (r.scalar) {
            if (i != index) arr.add(e);
        } else if (!r.keyField.empty()) {
            const char* k = e[r.keyField];
            if (!(k && r.id == k)) arr.add<JsonObject>()[r.keyField] = e[r.keyField];
        } else if (i < index) {
            arr.add<JsonObject>();  // kept as it is
        } else if (i > index) {
            // Moved down one: its fields, those a client can write.
            writableCopy(e, elementSchema_.as<JsonObjectConst>(), arr.add<JsonObject>());
        }
        i++;
    }
    if (out.overflowed()) {
        toast(r.title + ": out of memory");
        return;
    }
    std::string json;
    serializeJson(out, json);
    send(r.list, json, r.title, [this] { back(); });
}

void LvglUi::send(const std::string& path, const std::string& json, const std::string& what, std::function<void()> done) {
    if (offlineRefused(what, path)) return;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.set(path, json, [this, alive, gen, path, what, done](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        if (s != Status::Ok) {
            error(what, s, body);
            moving_ = false;
            showPlace();
            // Lists drawn again from the values the device has.
            for (auto& b : bound_) {
                if (b->widget == Widget::List || b->widget == Widget::Table) b->shown.clear();
            }
            syncAll();
            return;
        }
        connection(true);
        // A whole list replaced: the reply is the list read back.
        for (auto& b : bound_) {
            if ((b->widget == Widget::List || b->widget == Widget::Table) && b->item && b->item->path == path) {
                setValueAt(path, body);
                b->shown.clear();
                sync(*b);
            }
        }
        if (done) done();
    });
    if (!sent) {
        moving_ = false;
        toast(what + ": not sent");
    }
}

}  // namespace tesserui

#endif
