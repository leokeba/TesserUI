// How a page is laid out: rows, cards, groups, links, and logs.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

lv_obj_t* LvglUi::row(lv_obj_t* parent, bool column) {
    lv_obj_t* r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, column ? &columnStyle_ : &rowStyle_, 0);
    // A dot's glow draws beyond its object, and LVGL clips that to the
    // parent's content box: rows and cards let it through (they don't
    // scroll; the page does).
    lv_obj_set_overflow_visible(r, true);
    lv_obj_set_scrollable(r, false);
    return r;
}

lv_obj_t* LvglUi::label(lv_obj_t* parent, const std::string& t, bool grow) {
    lv_obj_t* l = lv_label_create(parent);
    setLabel(l, t.c_str());
    if (grow) {
        lv_obj_add_style(l, &growStyle_, 0);
        // Grown to the room left by the controls: a label too long for it
        // ends in dots, where wrapping broke a word per character.
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    }
    return l;
}

// A heading that opens and closes the body under it, built when it is first
// opened: a page's advanced settings are often most of it, and a board
// without PSRAM has no room for rows nobody looks at (section 10.2).
lv_obj_t* LvglUi::collapsible(lv_obj_t* parent, const std::string& t, std::function<void(lv_obj_t*)> build) {
    lv_obj_t* head = row(parent, false);
    lv_obj_set_clickable(head, true);
    lv_obj_t* l = lv_label_create(head);
    setLabel(l, LV_SYMBOL_RIGHT " " + t);
    lv_obj_set_style_text_opa(l, LV_OPA_80, 0);
    lv_obj_t* body = row(parent, true);
    lv_obj_set_hidden(body, true);
    auto fold = std::make_unique<Fold>();
    fold->ui = this;
    fold->body = body;
    fold->build = std::move(build);
    fold->draft = drafting_;
    fold->skip = skip_;
    lv_obj_add_event_cb(
        head,
        [](lv_event_t* e) {
            Fold* f = static_cast<Fold*>(lv_event_get_user_data(e));
            f->ui->toggle(*f, lv_event_get_target_obj(e));
        },
        LV_EVENT_CLICKED, fold.get());
    folds_.push_back(std::move(fold));
    return body;
}

void LvglUi::toggle(Fold& f, lv_obj_t* head) {
    bool opening = lv_obj_is_hidden(f.body);
    lv_obj_set_hidden(f.body, !opening);
    lv_obj_t* l = lv_obj_get_child(head, 0);
    // The symbol is the first 3 bytes (one private-use code point).
    std::string now = std::string(opening ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT) + (lv_label_get_text(l) + 3);
    lv_label_set_text(l, now.c_str());  // fitted when it was made
    if (!opening || !f.build) return;
    std::function<void(lv_obj_t*)> build;
    build.swap(f.build);
    size_t first = bound_.size();
    // As it was where the heading is: a form's draft, its submit button.
    size_t draft = drafting_;
    const Item* skip = skip_;
    drafting_ = f.draft;
    skip_ = f.skip;
    build(f.body);
    drafting_ = draft;
    skip_ = skip;
    filled(first);
    // What follows values of other pages: read with those there were.
    for (size_t i = first; i < bound_.size(); i++) {
        if (!bound_[i]->item || outside(*bound_[i]->item).empty()) continue;
        if (!watch_.path.empty()) client_.unsubscribe(watch_.path);
        watch_.path.clear();
        watch_.values.clear();
        watch_.has = false;
        watchOutside();
        break;
    }
    syncAll();
}

void LvglUi::filled(size_t first) {
    for (size_t i = first; i < bound_.size(); i++) {
        Bound& b = *bound_[i];
        if (b.widget == Widget::Select && b.item && !b.item->optionsFrom.empty()) loadChoices(b);
    }
}

// LVGL aborts, or draws nothing, when an allocation fails: a page stops
// before the heap is gone, with what the network and the values still need.
bool LvglUi::roomFor(lv_obj_t* parent) {
    if (tesser::freeHeap() >= kBuildReserve) return true;
    if (!cut_) {
        cut_ = true;
        lv_obj_t* l = label(parent, "No memory for the rest: open it on the web", false);
        lv_obj_set_style_text_color(l, lv_palette_main(LV_PALETTE_ORANGE), 0);
    }
    return false;
}

lv_obj_t* LvglUi::card(const Item& section) {
    lv_obj_t* c = lv_obj_create(content_);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c, m_.cardPad, 0);
    lv_obj_set_style_pad_row(c, m_.compact ? 2 : 4, 0);
    lv_obj_set_overflow_visible(c, true);  // a row's dot glow
    lv_obj_set_scrollable(c, false);
    if (section.label.empty()) return c;
    if (section.collapsed) {
        const Item* sec = &section;
        return collapsible(c, section.label, [this, sec](lv_obj_t* body) { this->section(body, *sec); });
    }
    lv_obj_t* t = label(c, section.label, false);
#if LV_FONT_MONTSERRAT_16
    if (!m_.compact) lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
#endif
    return c;
}

// What a card holds.
void LvglUi::section(lv_obj_t* body, const Item& c) {
    if (c.form) {
        form(body, c);
        return;
    }
    bool hasItems = anyShown(c.items);
    items(body, c.items);
    if (hasItems) {
        advanced(body, c.advancedItems);
    } else {
        items(body, c.advancedItems);
    }
}

void LvglUi::items(lv_obj_t* parent, const std::vector<Item>& list) {
    for (const Item& item : list) {
        if (!isShown(item) || &item == skip_) continue;
        if (!roomFor(parent)) return;
        switch (item.kind) {
            case ItemKind::Leaf:
                leaf(parent, item);
                break;
            case ItemKind::Text: {
                lv_obj_t* l = label(parent, item.label, false);
                lv_obj_set_width(l, LV_PCT(100));  // wrapped
                lv_obj_set_style_text_opa(l, LV_OPA_80, 0);
                break;
            }
            case ItemKind::Link:
                if (item.remote) {
                    link(parent, item, Route::to(item.path, item.path, true));  // the peer's menu
                } else {
                    Route to = Route::to(item.path, rootOf(item.path));
                    to.above = item.access;
                    link(parent, item, to);
                }
                break;
            case ItemKind::Section: {
                // Collapsible groups, tabs and what the schema's depth cut
                // become pages of their own (section 6.4).
                if (item.lazy || item.tabs || item.level >= 3) {
                    Route to = Route::to(item.path, rootOf(item.path));
                    to.above = item.access;
                    link(parent, item, to);
                    break;
                }
                lv_obj_t* sub = row(parent, true);
                lv_obj_set_style_pad_top(sub, 4, 0);
                Bound& b = bind(item, sub);
                b.section = true;
                lv_obj_t* h = label(sub, item.label, false);
                lv_obj_set_style_text_opa(h, LV_OPA_80, 0);
                lv_obj_set_style_text_color(h, lv_palette_lighten(LV_PALETTE_BLUE, 2), 0);
                if (item.form) {
                    form(sub, item);
                } else if (anyShown(item.items)) {
                    items(sub, item.items);
                    advanced(sub, item.advancedItems);
                } else {
                    items(sub, item.advancedItems);
                }
                break;
            }
        }
    }
}

void LvglUi::advanced(lv_obj_t* parent, const std::vector<Item>& list) {
    if (!anyShown(list)) return;
    const std::vector<Item>* all = &list;  // the page's, as long as its rows
    collapsible(parent, "Advanced", [this, all](lv_obj_t* body) { items(body, *all); });
}

void LvglUi::dot(lv_obj_t* parent, bool online) {
    lv_obj_t* d = lv_obj_create(parent);
    lv_obj_set_size(d, 10, 10);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(d, 0, 0);
    lv_obj_set_style_bg_color(d, online ? lv_palette_main(LV_PALETTE_GREEN) : lv_palette_main(LV_PALETTE_GREY), 0);
}

void LvglUi::link(lv_obj_t* parent, const Item& item, const Route& target) {
    lv_obj_t* r = row(parent, false);
    lv_obj_set_clickable(r, true);
    lv_obj_t* summary = nullptr;
    if (item.summary.empty()) {
        label(r, item.label, true);
    } else {
        // Its summary (ui.summary) under its label, once it has a value.
        lv_obj_t* names = row(r, true);
        lv_obj_set_flex_grow(names, 1);
        lv_obj_set_style_pad_row(names, 0, 0);
        lv_obj_set_clickable(names, false);  // taps go to the row
        lv_obj_set_flex_align(names, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        label(names, item.label, false);
        summary = label(names, "", false);
        lv_obj_set_style_text_opa(summary, LV_OPA_60, 0);
        lv_obj_set_hidden(summary, true);
    }
    if (item.remote) dot(r, item.online);
    lv_obj_t* chevron = lv_label_create(r);
    setLabel(chevron, LV_SYMBOL_RIGHT);
    Bound& b = bind(item, r);
    b.value = summary;
    b.widget = Widget::Link;
    b.control = r;
    b.target = target;
    lv_obj_add_event_cb(r, onEvent, LV_EVENT_CLICKED, &b);
    focusable(r);
}

// What this renderer doesn't draw yet: its label, and a note.
void LvglUi::webOnly(lv_obj_t* parent, const std::string& text) {
    lv_obj_t* r = row(parent, false);
    label(r, text, true);
    lv_obj_t* note = label(r, "web only", false);
    lv_obj_set_style_text_opa(note, LV_OPA_50, 0);
}

// A log (ui.widget "log", section 4): the node's events as lines in a box
// that scrolls, oldest first, and a button below it that clears what this
// screen holds. The events come with the node's subscription (section 7.8).
void LvglUi::log(lv_obj_t* parent, const Item& item) {
    lv_obj_t* l = label(parent, item.label, false);
    lv_obj_set_style_text_color(l, lv_palette_lighten(LV_PALETTE_BLUE, 2), 0);
    lv_obj_t* box = lv_obj_create(parent);
    lv_obj_set_size(box, LV_PCT(100), m_.compact ? 84 : 120);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_set_style_pad_all(box, 4, 0);
    lv_obj_set_style_pad_row(box, 0, 0);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_bg_color(box, lv_palette_darken(LV_PALETTE_GREY, 4), 0);

    logs_.push_back(std::make_unique<lcd::LogBox>(item, box, font_));
    lv_obj_t* clear = row(parent, false);
    lv_obj_set_style_pad_all(clear, 0, 0);
    lv_obj_set_flex_align(clear, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* b = lv_button_create(clear);
    lv_obj_set_height(b, m_.compact ? 22 : 26);
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_set_style_pad_ver(b, 0, 0);
    lv_obj_t* bl = lv_label_create(b);
    lv_label_set_text(bl, "Clear");
    lv_obj_center(bl);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { static_cast<lcd::LogBox*>(lv_event_get_user_data(e))->clear(); }, LV_EVENT_CLICKED,
                        logs_.back().get());
}

// A link's summary (ui.summary): its value as its readout would show it,
// booleans as On or Off; nothing while it has none.
void LvglUi::showSummary(Bound& b) {
    JsonVariantConst v = valueAt(b.item->summary);
    std::string t;
    if (v.is<bool>()) {
        t = v.as<bool>() ? "On" : "Off";
    } else if (!v.isNull() && !v.isUnbound()) {
        if (b.item->summaryLeaf.empty()) {
            t = text(v);
        } else {
            const Item& leaf = b.item->summaryLeaf[0];
            t = model::formatValue(v, leaf);
            const char* s = v.as<const char*>();
            for (size_t i = 0; s && i < leaf.options.size(); i++) {
                if (leaf.options[i].value == s) t = leaf.options[i].label;
            }
        }
    }
    if (t == lv_label_get_text(b.value)) return;
    setLabel(b.value, t);
    lv_obj_set_hidden(b.value, t.empty());
}

LvglUi::Bound& LvglUi::bind(const Item& item, lv_obj_t* r) {
    auto b = std::make_unique<Bound>();
    b->ui = this;
    b->index = bound_.size();
    b->item = &item;
    b->row = r;
    b->draft = drafting_;
    if (!item.bounds.empty() && (item.editable || item.isAction())) {
        follows_.push_back({b->index, item.min, item.max, item.hasMin && item.hasMax});
    }
    bound_.push_back(std::move(b));
    return *bound_.back();
}

}  // namespace tesserui

#endif
