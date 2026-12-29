// The page's values: subscriptions, polls, notifications, and the conditions
// that depend on them (sections 5.3 and 7.3).
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

constexpr uint32_t kRetryMs = 5000;

constexpr size_t kMaxParts = 3;  // a view's subscriptions: 4 with the events' (section 7.3)

constexpr uint32_t kPollMs = 1000;

bool hasNull(JsonVariantConst v) {
    if (v.isNull()) return true;
    if (v.is<JsonObjectConst>()) {
        for (JsonPairConst kv : v.as<JsonObjectConst>()) {
            if (hasNull(kv.value())) return true;
        }
    }
    return false;
}

void merge(JsonObject dst, JsonObjectConst patch) {
    for (JsonPairConst kv : patch) {
        JsonVariantConst v = kv.value();
        if (v.is<JsonObjectConst>()) {
            JsonObject child = dst[kv.key()].is<JsonObject>() ? dst[kv.key()].as<JsonObject>() : dst[kv.key()].to<JsonObject>();
            merge(child, v.as<JsonObjectConst>());
        } else {
            dst[kv.key()] = v;
        }
    }
}

}  // namespace

void LvglUi::pageParts() {
    parts_.clear();
    if (view_) {
        for (model::ViewSub& sub : model::viewSubs(*view_, remotes_)) {
            Part part;
            part.path = std::move(sub.path);
            part.keys = std::move(sub.keys);
            part.depth = sub.depth < 0 ? tesser::Query::kUnlimited : sub.depth;
            parts_.push_back(std::move(part));
        }
        return;
    }
    Part part;
    const std::string& list = route_.empty() ? empty_ : route_.back().list;
    if (!list.empty()) {
        // An element: its list, whole (subscriptions below a list are refused).
        part.path = list;
        part.depth = tesser::Query::kUnlimited;
    } else {
        part.path = page_.path;
        part.depth = page_.depth < 0 ? tesser::Query::kUnlimited : page_.depth;
        if (page_.hasKeys) part.keys = page_.keys;
    }
    parts_.push_back(std::move(part));
}

tesser::Query LvglUi::partQuery(const Part& part) {
    tesser::Query q;
    q.depth = part.depth;
    q.keys = part.keys;
    return q;
}

void LvglUi::subscribe() {
    pageParts();
    if (parts_.empty()) loading_ = false;
    // A view's nodes past the budget of subscriptions (section 7.3) are read
    // once a second.
    for (size_t i = 0; i < parts_.size(); i++) {
        if (i < kMaxParts) {
            subscribe(i);
        } else {
            pollLater(i);
        }
    }
}

void LvglUi::subscribe(size_t index) {
    Part& part = parts_[index];
    tesser::Query q = partQuery(part);
    q.interval = kThrottleMs;
    q.events = false;  // the events subscription's
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    part.subscribed = true;
    bool sent = client_.subscribe(
        part.path,
        [this, alive, gen, index](Status s, JsonVariantConst body) {
            if (alive.expired() || gen != gen_) return;
            Part& p = parts_[index];
            loading_ = false;
            if (s == Status::Ok) {
                connection(true);
                setValues(body, p.path);
                syncAll();
                return;
            }
            // One that timed out may have been taken: unsubscribed with the
            // page all the same.
            if (s != Status::Timeout) p.subscribed = false;
            if (s == Status::Busy || s == Status::NotAllowed) {
                pollLater(index);
                return;
            }
            if (s == Status::Timeout) connection(false);
            p.retry = true;
            if (retryTimer_) return;
            retryTimer_ = lv_timer_create(
                [](lv_timer_t* t) {
                    LvglUi* ui = static_cast<LvglUi*>(lv_timer_get_user_data(t));
                    lv_timer_delete(t);
                    ui->retryTimer_ = nullptr;
                    for (size_t i = 0; i < ui->parts_.size(); i++) {
                        if (!ui->parts_[i].retry) continue;
                        ui->parts_[i].retry = false;
                        ui->subscribe(i);
                    }
                },
                kRetryMs, this);
        },
        q);
    if (!sent) part.subscribed = false;
}

// No subscription to be had: read the part once a second.
void LvglUi::pollLater(size_t index) {
    parts_[index].polled = true;
    poll(index);
    if (pollTimer_) return;
    pollTimer_ = lv_timer_create(
        [](lv_timer_t* t) {
            LvglUi* ui = static_cast<LvglUi*>(lv_timer_get_user_data(t));
            for (size_t i = 0; i < ui->parts_.size(); i++) {
                if (ui->parts_[i].polled) ui->poll(i);
            }
        },
        kPollMs, this);
}

void LvglUi::poll() {
    for (size_t i = 0; i < parts_.size(); i++) poll(i);
}

void LvglUi::poll(size_t index) {
    if (parts_[index].reading) return;  // one read at a time
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    parts_[index].reading = client_.get(
        parts_[index].path,
        [this, alive, gen, index](Status s, JsonVariantConst body) {
            if (alive.expired()) return;
            if (gen != gen_) return;
            parts_[index].reading = false;
            loading_ = false;
            if (s != Status::Ok) {
                if (s == Status::Timeout) connection(false);
                return;
            }
            connection(true);
            setValues(body, parts_[index].path);
            syncAll();
        },
        partQuery(parts_[index]));
}

// What a subscription's snapshot or a read brought: the page's values, or
// for an element's page, its list's. A view's are those of its node, with
// what each part (at `at`) brings.
void LvglUi::setValues(JsonVariantConst body, const std::string& at) {
    if (!route_.empty() && !route_.back().list.empty()) {
        listValue_.set(body);
        values_.set(elementOf(listValue_.as<JsonVariantConst>()));
    } else if (view_) {
        applyTo(values_, page_.path, at, body);
    } else {
        values_.set(body);
    }
    hasValues_ = true;
}

JsonVariantConst LvglUi::elementOf(JsonVariantConst list) const {
    const Route& r = route_.back();
    if (r.keyField.empty()) return list[static_cast<size_t>(strtoul(r.id.c_str(), nullptr, 10))];
    for (JsonVariantConst e : list.as<JsonArrayConst>()) {
        const char* k = e[r.keyField];
        if (k && r.id == k) return e;
    }
    return JsonVariantConst();
}

void LvglUi::unsubscribe() {
    // Each unsubscribes every subscription at its path, the events' too.
    auto end = [this](const std::string& path) {
        if (path.empty()) return;
        client_.unsubscribe(path);
        if (path == eventsPath_) eventsPath_.clear();
    };
    for (const std::string* p : {&subscribed_, &watch_.path, &stubPath_}) end(*p);
    for (const Part& p : parts_) {
        if (p.subscribed) end(p.path);
    }
    parts_.clear();
    watch_.path.clear();
    stubPath_.clear();
    subscribed_.clear();
    if (pollTimer_) lv_timer_delete(pollTimer_);
    pollTimer_ = nullptr;
    if (retryTimer_) lv_timer_delete(retryTimer_);
    retryTimer_ = nullptr;
}

void LvglUi::onNotification(JsonObjectConst envelope) {
    const char* op = envelope["op"];
    const char* path = envelope["path"];
    if (!op || !path) return;
    if (strcmp(op, "event") == 0) {
        eventNotified(path, envelope["body"]);
        return;
    }
    if (strcmp(op, "change") != 0) return;
    if (watching_) {
        // The menu: a stub changed (a null), or notifications were lost.
        if (envelope["overflow"].as<bool>() || hasNull(envelope["body"])) {
            if (!menuTimer_) {
                menuTimer_ = lv_timer_create(
                    [](lv_timer_t* t) {
                        LvglUi* ui = static_cast<LvglUi*>(lv_timer_get_user_data(t));
                        lv_timer_delete(t);
                        ui->menuTimer_ = nullptr;
                        ui->refreshMenu();
                    },
                    300, this);  // a few mounts at once: one read
            }
        }
        return;
    }
    if (!stubPath_.empty() && model::isUnder(stubPath_, path) && hasNull(envelope["body"])) readStub();
    if (!watch_.path.empty() && watch_.has && (model::isUnder(path, watch_.path) || model::isUnder(watch_.path, path))) {
        applyTo(watch_.values, watch_.path, path, envelope["body"]);
        followBounds();
        for (auto& b : bound_) conditions(*b);
    }
    if (!hasValues_) return;
    if (envelope["overflow"].as<bool>()) {
        // Notifications were lost: read the page again.
        poll();
        return;
    }
    const std::string& list = route_.empty() ? empty_ : route_.back().list;
    if (!list.empty()) {
        // The list, whole, or a patch of an ancestor holding it.
        if (!model::isUnder(list, path)) return;
        JsonVariantConst v = envelope["body"];
        for (std::string_view seg : segmentsOf(std::string_view(list).substr(std::string_view(path) == "/" ? 0 : strlen(path)))) {
            v = v[std::string(seg)];
        }
        if (v.isUnbound()) return;
        setValues(v, list);
        syncAll();
        return;
    }
    apply(path, envelope["body"]);
    syncAll();
}

// A merge patch at `path` (section 7.3), into the page's values.
void LvglUi::apply(std::string_view path, JsonVariantConst body) { applyTo(values_, page_.path, path, body); }

// The same into `doc`, the values below `at`.
void LvglUi::applyTo(JsonDocument& doc, const std::string& at, std::string_view path, JsonVariantConst body) {
    if (model::isUnder(path, at)) {
        std::vector<std::string_view> rel = segmentsOf(path.substr(at == "/" ? 0 : at.size()));
        if (rel.empty()) {
            if (body.is<JsonObjectConst>()) {
                JsonObject root = doc.is<JsonObject>() ? doc.as<JsonObject>() : doc.to<JsonObject>();
                merge(root, body.as<JsonObjectConst>());
            } else {
                doc.set(body);
            }
            return;
        }
        JsonObject node = doc.is<JsonObject>() ? doc.as<JsonObject>() : doc.to<JsonObject>();
        for (size_t i = 0; i + 1 < rel.size(); i++) {
            std::string key(rel[i]);
            node = node[key].is<JsonObject>() ? node[key].as<JsonObject>() : node[key].to<JsonObject>();
        }
        std::string key(rel.back());
        if (body.is<JsonObjectConst>()) {
            JsonObject child = node[key].is<JsonObject>() ? node[key].as<JsonObject>() : node[key].to<JsonObject>();
            merge(child, body.as<JsonObjectConst>());
        } else {
            node[key] = body;
        }
    } else if (model::isUnder(at, path)) {
        // A notification for an ancestor: the page's part of it.
        JsonVariantConst sub = body;
        for (std::string_view s : segmentsOf(std::string_view(at).substr(path == "/" ? 0 : path.size()))) {
            sub = sub[std::string(s)];
        }
        if (sub.isUnbound()) return;
        if (sub.is<JsonObjectConst>()) {
            JsonObject root = doc.is<JsonObject>() ? doc.as<JsonObject>() : doc.to<JsonObject>();
            merge(root, sub.as<JsonObjectConst>());
        } else {
            doc.set(sub);
        }
    }
}

JsonVariantConst LvglUi::valueAt(std::string_view path) const {
    const std::string& at = page_.path;
    if (!hasValues_ || !model::isUnder(path, at)) return JsonVariantConst();
    JsonVariantConst v = values_.as<JsonVariantConst>();
    for (std::string_view s : segmentsOf(path.substr(at == "/" ? 0 : at.size()))) {
        v = v[std::string(s)];
        if (v.isUnbound()) break;
    }
    return v;
}

void LvglUi::setValueAt(std::string_view path, JsonVariantConst value) {
    if (!hasValues_ || !model::isUnder(path, page_.path)) return;
    apply(path, JsonVariantConst());
    // Replace rather than merge: the reply is the whole value read back.
    const std::string& at = page_.path;
    std::vector<std::string_view> rel = segmentsOf(path.substr(at == "/" ? 0 : at.size()));
    if (rel.empty()) {
        values_.set(value);
        return;
    }
    JsonObject node = values_.is<JsonObject>() ? values_.as<JsonObject>() : values_.to<JsonObject>();
    for (size_t i = 0; i + 1 < rel.size(); i++) {
        std::string key(rel[i]);
        node = node[key].is<JsonObject>() ? node[key].as<JsonObject>() : node[key].to<JsonObject>();
    }
    node[std::string(rel.back())] = value;
}

bool LvglUi::onPage(std::string_view path) const {
    if (!model::isUnder(path, page_.path)) return false;
    if (!page_.hasKeys) return true;
    std::vector<std::string_view> rel = segmentsOf(path.substr(page_.path == "/" ? 0 : page_.path.size()));
    return rel.empty() || ("," + page_.keys + ",").find("," + std::string(rel[0]) + ",") != std::string::npos;
}

JsonVariantConst LvglUi::followed(std::string_view path) const {
    if (onPage(path)) return valueAt(path);
    if (!watch_.has || !model::isUnder(path, watch_.path)) return JsonVariantConst();
    JsonVariantConst v = watch_.values.as<JsonVariantConst>();
    for (std::string_view seg : segmentsOf(path.substr(watch_.path == "/" ? 0 : watch_.path.size()))) v = v[std::string(seg)];
    return v;
}

bool LvglUi::holds(const std::vector<model::Condition>& conds) const {
    for (const model::Condition& c : conds) {
        // Not read (yet, or a list's): the test passes.
        if (!onPage(c.path) && !(watch_.has && model::isUnder(c.path, watch_.path))) continue;
        if (!model::holds(c, followed(c.path))) return false;
    }
    return true;
}

void LvglUi::conditions(Bound& b) {
    if (!b.item || !b.row) return;
    if (!b.item->visibleWhen.empty()) {
        lv_obj_set_hidden(b.row, !(holds(b.item->visibleWhen)));
    }
    // Enabled: by its conditions, the client's level, the node online, and
    // for a call, not while it is in flight.
    bool on = (b.item->enabledWhen.empty() || holds(b.item->enabledWhen)) && allowed(*b.item) && !offline_;
    if (b.item->isAction() && b.pending > 0 && b.item->widget != Widget::Hold) on = false;
    if (!on && b.hold) {
        // LVGL tells a disabled button nothing, its release included: the
        // calls would go on without a finger.
        lv_timer_delete(b.hold);
        b.hold = nullptr;
        if (!offline_) call(b, "false");
    }
    auto set = [on](lv_obj_t* o) {
        if (on) {
            lv_obj_remove_state(o, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(o, LV_STATE_DISABLED);
        }
    };
    for (lv_obj_t* o : {b.control, b.button, b.minus, b.plus, b.zero}) {
        if (!o || b.widget == Widget::Link || b.section) continue;
        if (b.widget == Widget::Flags || b.widget == Widget::Color || b.widget == Widget::List || b.widget == Widget::Table) {
            // Their controls are inside.
            uint32_t n = lv_obj_get_child_count(o);
            for (uint32_t i = 0; i < n; i++) {
                lv_obj_t* c = lv_obj_get_child(o, static_cast<int32_t>(i));
                set(c);
                if (b.widget == Widget::Color) set(lv_obj_get_child(c, 1));
            }
            continue;
        }
        set(o);
    }
}

void LvglUi::syncAll() {
    followBounds();
    for (auto& b : bound_) {
        sync(*b);
        conditions(*b);
    }
}

}  // namespace tesserui

#endif
