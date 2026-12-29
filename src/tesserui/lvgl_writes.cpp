// What the UI sends: writes, calls, and drafts (forms and object arguments,
// section 7.4).
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

constexpr const char* kUnconfirmedWrite = "The write wasn't confirmed";

}  // namespace

void LvglUi::commit(Bound& b, const std::string& json) {
    if (json.empty()) return;
    if (b.draft) {
        b.edited = true;
        b.dirty = false;
        draftChanged(b.draft - 1);
        return;
    }
    if (b.item->confirm.empty()) {
        write(b, json);
        return;
    }
    if (json == b.shown) {  // nothing to ask about
        restore(b);
        return;
    }
    b.unsent = true;
    size_t index = b.index;
    ask(b.item->confirm,
        [this, index, json] {
            bound_[index]->unsent = false;
            write(*bound_[index], json);
        },
        [this, index] { restore(*bound_[index]); });
}

void LvglUi::restore(Bound& b) {
    b.unsent = false;
    b.shown.clear();
    sync(b);
}

bool LvglUi::offlineRefused(const std::string& what) {
    if (!offline_) return false;
    toast(what + ": the node is offline", true);
    return true;
}

void LvglUi::write(Bound& b, const std::string& json) {
    if (offlineRefused(b.item->label)) {
        b.shown.clear();
        sync(b);
        return;
    }
    b.stalled = false;  // an edit: keep-alives again
    b.pending++;
    b.sent = json;
    b.lastSent = lv_tick_get();
    b.dirty = false;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    size_t index = b.index;
    std::string path = b.item->path;
    bool sent = client_.set(path, json, [this, alive, gen, index, path](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        Bound& bb = *bound_[index];
        bb.pending--;
        if (s == Status::Ok) {
            connection(true);
            // The reply is the value read back (section 7.4).
            if (bb.pending == 0) setValueAt(path, body);
            // back() was called and the page goes at LVGL's next pass: its
            // route is gone already.
            if (showPending_ || route_.empty()) return;
            // A keyed element renamed: its page is at its new key now.
            Route& r = route_.back();
            if (!r.keyField.empty() && path == r.path + "/" + r.keyField && body.is<const char*>()) {
                r.id = body.as<const char*>();
                r.path = r.list + "/" + r.id;
                r.title = r.id;
                requestShow();
                return;
            }
        } else if (s == Status::Timeout) {
            const char* reason = body["reason"];
            if (reason && strcmp(reason, "no_answer") == 0) {
                // A relayed write the gateway could not confirm may have
                // landed (DESIGN §7.4): warn, read the path back once, and
                // show what the node reports. The write is not sent again:
                // a set may carry an action that must not run twice. The
                // restore below stands until the read-back arrives.
                connection(false);
                toast(kUnconfirmedWrite, model::Toast::Warn);
                // A newer write in flight (a dragged slider's) shows its own
                // reply; so does one sent before the read-back arrives.
                std::string written = bb.sent;
                if (bb.pending == 0) client_.get(path, [this, alive, gen, index, path, written](Status gs, JsonVariantConst back) {
                    if (alive.expired() || gen != gen_ || gs != Status::Ok) return;
                    connection(true);
                    Bound& rb = *bound_[index];
                    if (rb.pending > 0 || rb.sent != written) return;
                    JsonDocument doc;
                    // Only its own toast goes, not one shown since.
                    if (toast_ && deserializeJson(doc, written) == DeserializationError::Ok &&
                        doc.as<JsonVariantConst>() == back &&
                        strcmp(lv_label_get_text(toastLabel_), kUnconfirmedWrite) == 0) {
                        lv_obj_set_hidden(toast_, true);
                        toastUntil_ = 0;
                    }
                    setValueAt(path, back);
                    rb.shown.clear();  // show the read-back, as the restore does
                    sync(rb);
                    conditions(rb);
                    for (auto& other : bound_) conditions(*other);
                });
            } else {
                error(bb.item->label, s, body);
            }
        } else {
            error(bb.item->label, s, body);
        }
        if (bb.pending == 0) {
            bb.shown.clear();  // show the confirmed value, or restore it
            sync(bb);
            conditions(bb);
            for (auto& other : bound_) conditions(*other);
        }
    });
    if (!sent) {
        b.pending--;
        toast(b.item->label + ": not sent", true);
        b.shown.clear();
        sync(b);
    }
}

void LvglUi::confirmThen(Bound& b, const std::string& arg) {
    if (b.item->confirm.empty()) {
        call(b, arg);
        return;
    }
    size_t index = b.index;
    ask(b.item->confirm, [this, index, arg] { call(*bound_[index], arg); });
}

void LvglUi::call(Bound& b, const std::string& arg) {
    if (offlineRefused(b.item->label)) return;
    bool hold = b.item->widget == Widget::Hold;
    bool release = hold && arg == "false";
    // A hold's repeat waits for the last one: through a gateway, they would
    // pile up past its maxPending, and the release be refused. The release
    // goes at once.
    if (b.pending > 0 && !release) return;
    b.pending++;
    if (!hold) {
        lv_obj_add_state(b.button, LV_STATE_DISABLED);  // while the call is in flight
        lv_obj_set_hidden(b.result, true);
    }
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    size_t index = b.index;
    bool sent = client_.set(b.item->path, arg, [this, alive, gen, index, hold, release](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        Bound& bb = *bound_[index];
        bb.pending--;
        if (!hold) {
            lv_obj_remove_state(bb.button, LV_STATE_DISABLED);
            conditions(bb);
        }
        const char* reason = body["reason"];
        if (release && s == Status::Busy && reason && strcmp(reason, "pending_limit") == 0 && !bb.hold && bb.releases < 5) {
            // A release the gateway had no room for is sent again, 200 ms
            // later: the device would stop only at its timeout.
            bb.releases++;
            bb.release = lv_timer_create(
                [](lv_timer_t* t) {
                    Bound* rb = static_cast<Bound*>(lv_timer_get_user_data(t));
                    lv_timer_delete(t);
                    rb->release = nullptr;
                    rb->ui->call(*rb, "false");
                },
                200, &bb);
            return;
        }
        if (s == Status::Timeout && reason && strcmp(reason, "no_answer") == 0) {
            // A relayed action the gateway could not confirm may have run
            // (DESIGN §7.4): warn, don't show the relay's message as an
            // error, and don't send it again. The header dot stays red.
            connection(false);
            toast("The action wasn't confirmed", model::Toast::Warn);
            return;
        }
        if (s != Status::Ok) {
            error(bb.item->label, s, body);
            return;
        }
        connection(true);
        if (bb.item->auth == "login") {
            signedIn(*bb.item, body);
            return;
        }
        if (!hold && !body.isNull() && !body.isUnbound()) {
            // A reply other than null is shown by the button.
            std::string t = std::string(LV_SYMBOL_OK " ") + text(body);
            setLabel(bb.result, t.c_str());
            lv_obj_set_hidden(bb.result, false);
        }
    });
    if (!sent) {
        b.pending--;
        if (!hold) lv_obj_remove_state(b.button, LV_STATE_DISABLED);
        toast(b.item->label + ": not sent", true);
    }
}

// A form (ui.form): its controls edit a draft; Apply sends one patch to the
// object, the edited values and the submit action (section 7.4); Reset
// discards the draft.
void LvglUi::form(lv_obj_t* parent, const Item& sec) {
    size_t d = drafts_.size();
    Draft dr;
    dr.path = sec.path;
    dr.item = &sec;
    const Item* submit = nullptr;
    for (const Item& i : sec.items) {
        if (i.kind == ItemKind::Leaf && i.isAction() && i.submit) {
            submit = &i;
            break;
        }
    }
    if (submit) dr.submit = submit->name;
    drafts_.push_back(dr);
    size_t savedDraft = drafting_;
    const Item* savedSkip = skip_;
    drafting_ = d + 1;
    skip_ = submit;  // its button is the form's
    if (anyShown(sec.items)) {
        items(parent, sec.items);
        advanced(parent, sec.advancedItems);
    } else {
        items(parent, sec.advancedItems);
    }
    drafting_ = savedDraft;
    skip_ = savedSkip;

    lv_obj_t* line = row(parent, false);
    Bound& reset = bind(sec, nullptr);
    reset.section = true;
    reset.draft = 0;
    reset.draftReset = d + 1;
    lv_obj_t* rb = lv_button_create(line);
    lv_obj_t* rl = lv_label_create(rb);
    setLabel(rl, "Reset");
    lv_obj_add_state(rb, LV_STATE_DISABLED);  // until something is edited
    lv_obj_add_event_cb(rb, onEvent, LV_EVENT_CLICKED, &reset);
    Bound& apply = bind(submit ? *submit : sec, nullptr);
    apply.section = true;
    apply.draft = 0;
    apply.draftApply = d + 1;
    lv_obj_t* ab = lv_button_create(line);
    lv_obj_set_flex_grow(ab, 1);
    if (submit && submit->style == "danger") lv_obj_set_style_bg_color(ab, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_t* al = lv_label_create(ab);
    setLabel(al, submit ? submit->label.c_str() : "Apply");
    lv_obj_center(al);
    lv_obj_add_event_cb(ab, onEvent, LV_EVENT_CLICKED, &apply);
    focusable(rb);
    focusable(ab);
    drafts_[d].reset = rb;
    drafts_[d].apply = ab;
}

// An action taking an object: one input per field, then the button.
// Untouched fields are left out, so the device uses its defaults.
void LvglUi::params(lv_obj_t* parent, const Item& act) {
    lv_obj_t* r = row(parent, true);
    size_t d = drafts_.size();
    Draft dr;
    dr.path = act.path;
    dr.action = true;
    dr.item = &act;
    drafts_.push_back(dr);
    size_t saved = drafting_;
    drafting_ = d + 1;
    size_t first = bound_.size();
    for (const Item& p : act.params) {
        if (!p.hidden) leaf(r, p);
    }
    drafting_ = saved;
    // Inputs start at the field's lowest value, else 0.
    for (size_t i = first; i < bound_.size(); i++) {
        Bound& f = *bound_[i];
        if (!f.item || !f.control) continue;
        double start = clampTo(*f.item, f.item->hasMin ? f.item->min : 0);
        if (f.widget == Widget::Number) {
            Item plain = *f.item;
            plain.unit.clear();
            lv_textarea_set_text(f.control, model::formatNumber(start, plain).c_str());
            numberUnit(f, start);
        } else if (f.widget == Widget::Slider || f.widget == Widget::Knob) {
            setPosition(f.control, static_cast<int32_t>(lround(start * f.scale)));
            if (f.value) setLabel(f.value, model::formatShown(start, *f.item).c_str());
        }
    }
    Bound& b = bind(act, nullptr);
    b.section = true;
    b.draft = 0;
    b.draftApply = d + 1;
    b.button = lv_button_create(r);
    lv_obj_set_width(b.button, LV_PCT(100));
    if (act.style == "danger") lv_obj_set_style_bg_color(b.button, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_t* t = lv_label_create(b.button);
    setLabel(t, act.label.c_str());
    lv_obj_center(t);
    lv_obj_add_event_cb(b.button, onEvent, LV_EVENT_CLICKED, &b);
    focusable(b.button);
    b.result = lv_label_create(r);
    lv_obj_set_width(b.result, LV_PCT(100));
    lv_label_set_long_mode(b.result, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_opa(b.result, LV_OPA_80, 0);
    lv_obj_set_hidden(b.result, true);
    drafts_[d].apply = b.button;
    drafts_[d].result = b.result;
}

void LvglUi::draftChanged(size_t d) {
    Draft& dr = drafts_[d];
    if (!dr.reset) return;
    bool any = false;
    for (auto& b : bound_) {
        if (b->draft == d + 1 && b->edited) any = true;
    }
    if (any) {
        lv_obj_remove_state(dr.reset, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(dr.reset, LV_STATE_DISABLED);
    }
}

void LvglUi::resetDraft(size_t d) {
    for (auto& b : bound_) {
        if (b->draft != d + 1 || !b->edited) continue;
        b->edited = false;
        b->shown.clear();
        sync(*b);
    }
    draftChanged(d);
}

void LvglUi::submitDraft(size_t d) {
    Draft& dr = drafts_[d];
    if (dr.busy || offlineRefused(dr.item->label)) return;
    JsonDocument patch;
    JsonObject root = patch.to<JsonObject>();
    for (auto& bp : bound_) {
        Bound& b = *bp;
        if (b.draft != d + 1 || !b.item) continue;
        b.sent.clear();
        if (!b.edited) continue;
        std::string json = controlJson(b);
        b.sent = json;
        JsonDocument v;
        if (json.empty() || deserializeJson(v, json)) continue;
        // Paths relative to the form's object, or to the argument.
        std::string rel = dr.action ? b.item->path : b.item->path.substr(dr.path == "/" ? 1 : dr.path.size() + 1);
        std::vector<std::string_view> segs = segmentsOf(rel);
        if (segs.empty()) continue;
        JsonObject node = root;
        for (size_t i = 0; i + 1 < segs.size(); i++) {
            std::string k(segs[i]);
            node = node[k].is<JsonObject>() ? node[k].as<JsonObject>() : node[k].to<JsonObject>();
        }
        node[std::string(segs.back())] = v.as<JsonVariantConst>();
    }
    // The submit action runs after the values (TesserAPI section 6.3).
    if (!dr.submit.empty()) root[dr.submit] = nullptr;
    std::string body;
    serializeJson(patch, body);
    std::string question;
    if (dr.action) {
        question = dr.item->confirm;
    } else {
        for (const Item& i : dr.item->items) {
            if (i.name == dr.submit && i.isAction()) question = i.confirm;
        }
    }
    auto go = [this, d, body] {
        Draft& g = drafts_[d];
        g.busy = true;
        lv_obj_add_state(g.apply, LV_STATE_DISABLED);
        if (g.result) lv_obj_set_hidden(g.result, true);
        std::weak_ptr<int> alive = alive_;
        uint32_t gen = gen_;
        bool sent = client_.set(g.path, body, [this, alive, gen, d](Status s, JsonVariantConst reply) {
            if (alive.expired() || gen != gen_) return;
            Draft& r = drafts_[d];
            r.busy = false;
            lv_obj_remove_state(r.apply, LV_STATE_DISABLED);
            if (s != Status::Ok) {
                error(r.item->label, s, reply);  // the draft stays
                return;
            }
            connection(true);
            if (r.action && r.item->auth == "login") {
                signedIn(*r.item, reply);
                return;
            }
            if (r.action) {
                if (!reply.isNull() && !reply.isUnbound() && r.result) {
                    std::string t = std::string(LV_SYMBOL_OK " ") + text(reply);
                    setLabel(r.result, t.c_str());
                    lv_obj_set_hidden(r.result, false);
                }
                return;
            }
            // Applied: the draft goes, the device's values show. A field
            // edited since stays in it.
            if (reply.is<JsonObjectConst>() && hasValues_) apply(r.path, reply);
            for (auto& b : bound_) {
                if (b->draft == d + 1 && !(b->edited && controlJson(*b) != b->sent)) {
                    b->edited = false;
                    b->shown.clear();
                }
            }
            syncAll();
            draftChanged(d);
        });
        if (!sent) {
            g.busy = false;
            lv_obj_remove_state(g.apply, LV_STATE_DISABLED);
            toast(g.item->label + ": not sent", true);
        }
    };
    if (question.empty()) {
        go();
    } else {
        ask(question, go);
    }
}

}  // namespace tesserui

#endif
