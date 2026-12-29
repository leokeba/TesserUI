// What a page depends on besides its values: values outside the page, a
// node's online state, keep-alives.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

// The values `item` follows that the page's subscription doesn't bring.
std::vector<std::string> LvglUi::outside(const Item& item) const {
    std::vector<std::string> out;
    for (const auto* conds : {&item.visibleWhen, &item.enabledWhen}) {
        for (const model::Condition& c : *conds) {
            if (!onPage(c.path)) out.push_back(c.path);
        }
    }
    if (!item.bounds.empty() && !onPage(item.bounds)) out.push_back(item.bounds);
    return out;
}

// Conditions and bounds on values outside the page: one subscription at
// their common ancestor, with its children on the way as keys.
void LvglUi::watchOutside() {
    std::vector<std::string> paths;
    int below = 0;  // bounds may be an object, {min, max}
    for (auto& b : bound_) {
        if (!b->item) continue;
        for (std::string& p : outside(*b->item)) {
            if (b->item->bounds == p) below = 1;
            paths.push_back(std::move(p));
        }
    }
    if (paths.empty()) return;
    std::vector<std::string_view> common = segmentsOf(paths[0]);
    common.pop_back();  // the parent of a value, at least
    for (const std::string& p : paths) {
        std::vector<std::string_view> segs = segmentsOf(p);
        size_t n = 0;
        while (n < common.size() && n + 1 < segs.size() && common[n] == segs[n]) n++;
        common.resize(n);
    }
    std::string at = "/";
    for (std::string_view seg : common) at = model::joinPath(at, seg);
    std::string keys;
    int depth = 0;
    for (const std::string& p : paths) {
        std::vector<std::string_view> segs = segmentsOf(p);
        std::string first(segs[common.size()]);
        if (("," + keys + ",").find("," + first + ",") == std::string::npos) keys += (keys.empty() ? "" : ",") + first;
        int d = static_cast<int>(segs.size() - common.size());  // a value directly below: 1
        if (d > depth) depth = d;
    }
    tesser::Query q;
    q.keys = keys;
    q.depth = depth + below;
    q.events = false;
    q.interval = kThrottleMs;
    watch_.path = at;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.subscribe(at, [this, alive, gen, at](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_ || watch_.path != at) return;
        if (s != Status::Ok) {
            watch_.path.clear();  // such conditions pass, as before
            return;
        }
        watch_.values.set(body);
        watch_.has = true;
        followBounds();
        for (auto& b : bound_) conditions(*b);
    }, q);
    if (!sent) watch_.path.clear();
}

// A remote node's online state (section 7.6): its stub, below its parent
// (/peers). A null for it in a notification: read the stub again.
void LvglUi::watchNode() {
    std::string root = nodeRoot();
    if (root == root_) return;
    std::string parent = model::parentPath(root);
    std::string name = root.substr(root.rfind('/') + 1);
    tesser::Query q;
    q.keys = name;
    q.depth = 1;
    q.events = false;
    q.interval = 1000;
    stubPath_ = parent;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.subscribe(parent, [this, alive, gen](Status s, JsonVariantConst) {
        if (alive.expired() || gen != gen_ || s == Status::Ok) return;
        stubPath_.clear();
    }, q);
    if (!sent) stubPath_.clear();
    readStub();
}

void LvglUi::readStub() {
    std::string root = nodeRoot();
    if (root == root_) return;
    std::string parent = model::parentPath(root);
    std::string name = root.substr(root.rfind('/') + 1);
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = 1;
    q.keys = name;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    client_.get(parent, [this, alive, gen, root, name](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_ || s != Status::Ok) return;
        JsonObjectConst stub = body["children"][name];
        if (stub.isNull()) return;
        if (lcd::NodeAccess::Node* a = access_.find(root)) {
            if (const char* id = stub["id"]) a->device = id;
        }
        bool online = !(stub["online"].is<bool>() && !stub["online"].as<bool>());
        setOffline(!online);
    }, q);
}

void LvglUi::setOffline(bool offline) {
    if (offline == offline_) return;
    offline_ = offline;
    // Dimmed, its controls disabled and its writes refused, until back.
    if (content_) lv_obj_set_style_opa(content_, offline ? LV_OPA_50 : LV_OPA_COVER, 0);
    if (dot_) {
        lv_obj_set_style_bg_color(dot_, offline ? lv_palette_main(LV_PALETTE_GREY)
                                                : online_ ? lv_palette_main(LV_PALETTE_GREEN) : lv_palette_main(LV_PALETTE_RED), 0);
    }
    if (offline) {
        toast("The node is offline", model::Toast::Warn);
    } else if (hasValues_) {
        poll();  // what it is now
    }
    showPlace();
    for (auto& b : bound_) conditions(*b);
}

bool LvglUi::offlineAt(std::string_view path) const {
    if (offline_) return true;
    for (const std::string& root : away_) {
        if (model::isUnder(path, root)) return true;
    }
    return false;
}

// The nodes a view of this one shows (section 8): each one's online state,
// from their stubs, which one subscription covers when they have the same
// parent (/peers). The rest, or all when it is refused, are read again every
// few seconds.
void LvglUi::watchNodes() {
    constexpr uint32_t kStubsMs = 5000;
    auto add = [](std::vector<std::string>& to, const std::string& root) {
        for (const std::string& r : to) {
            if (r == root) return;
        }
        to.push_back(root);
    };
    for (const model::ViewPart& part : view_->parts) {
        std::string root = rootOf(part.path);
        if (!root.empty() && root != root_) add(shown_, root);
    }
    if (shown_.empty()) return;
    std::string parent = model::parentPath(shown_[0]);
    std::string keys;
    bool all = true;
    for (const std::string& root : shown_) {
        if (model::parentPath(root) != parent) {
            all = false;
            continue;
        }
        keys += (keys.empty() ? "" : ",") + root.substr(root.rfind('/') + 1);
    }
    auto later = [this] {
        if (stubTimer_) return;
        stubTimer_ = lv_timer_create([](lv_timer_t* t) { static_cast<LvglUi*>(lv_timer_get_user_data(t))->readStubs(); }, kStubsMs, this);
    };
    tesser::Query q;
    q.keys = keys;
    q.depth = 1;
    q.events = false;
    q.interval = 1000;
    stubPath_ = parent;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.subscribe(parent, [this, alive, gen, later](Status s, JsonVariantConst) {
        if (alive.expired() || gen != gen_ || s == Status::Ok) return;
        stubPath_.clear();
        later();
    }, q);
    if (!sent) stubPath_.clear();
    if (!sent || !all) later();
    readStubs();
}

void LvglUi::readStubs() {
    std::vector<std::string> parents;
    for (const std::string& root : shown_) {
        std::string parent = model::parentPath(root);
        bool asked = false;
        for (const std::string& p : parents) asked = asked || p == parent;
        if (asked) continue;
        parents.push_back(parent);
        tesser::Query q;
        q.view = tesser::View::Schema;
        q.depth = 1;
        std::string keys;
        for (const std::string& r : shown_) {
            if (model::parentPath(r) == parent) keys += (keys.empty() ? "" : ",") + r.substr(r.rfind('/') + 1);
        }
        q.keys = keys;
        std::weak_ptr<int> alive = alive_;
        uint32_t gen = gen_;
        client_.get(parent, [this, alive, gen, parent](Status s, JsonVariantConst body) {
            if (alive.expired() || gen != gen_ || s != Status::Ok) return;
            for (const std::string& r : shown_) {
                if (model::parentPath(r) != parent) continue;
                JsonObjectConst stub = body["children"][r.substr(r.rfind('/') + 1)];
                if (!stub.isNull()) nodeState(r, !(stub["online"].is<bool>() && !stub["online"].as<bool>()));
            }
        }, q);
    }
}

// One of a view's nodes: offline, its rows are dimmed and refuse; back, their
// values are read again, or the view drawn again if it had nothing of it.
void LvglUi::nodeState(const std::string& root, bool online) {
    size_t at = 0;
    while (at < away_.size() && away_[at] != root) at++;
    if (online == (at == away_.size())) return;
    if (online) {
        away_.erase(away_.begin() + static_cast<std::ptrdiff_t>(at));
        bool drawn = true;
        for (const std::string& r : missing_) drawn = drawn && r != root;
        if (drawn) {
            poll();
        } else {
            redraw_ = true;
        }
    } else {
        away_.push_back(root);
        bool drawn = true;
        for (const std::string& r : missing_) drawn = drawn && r != root;
        if (drawn) toast(root.substr(root.rfind('/') + 1) + " is offline", model::Toast::Warn);
    }
    dimAway(0);
    for (auto& b : bound_) conditions(*b);
}

void LvglUi::dimAway(size_t first) {
    if (shown_.empty()) return;
    for (size_t i = first; i < bound_.size(); i++) {
        Bound& b = *bound_[i];
        if (!b.item || b.section || !b.row) continue;
        if (offlineAt(b.item->path)) {
            lv_obj_set_style_opa(b.row, LV_OPA_50, 0);
        } else {
            lv_obj_remove_local_style_prop(b.row, LV_STYLE_OPA, 0);
        }
    }
}

// Keep-alives (section 7.4): a value other than 0 or false with ui.keepalive
// is re-sent every `keepalive` ms while shown, connected and enabled, so a
// device's dead-man timer keeps it; a refusal stops it until the next edit.
void LvglUi::keepAlive(uint32_t now) {
    if (!online_) return;
    for (auto& bp : bound_) {
        Bound& b = *bp;
        if (!b.item || !b.item->keepalive || b.stalled || b.unsent || b.keeping || b.pending > 0 || b.draft || b.forAction || !b.control) continue;
        if (offlineAt(b.item->path)) continue;
        if (b.item->isAction() || now - b.lastKeep < b.item->keepalive) continue;
        if (lv_obj_has_state(b.control, LV_STATE_DISABLED) || typing_ == &b) continue;
        bool shown = true;
        for (lv_obj_t* o = b.control; o; o = lv_obj_get_parent(o)) {
            if (lv_obj_is_hidden(o)) shown = false;  // a closed group, a hidden row
        }
        if (!shown) continue;
        std::string json = controlJson(b);  // the value on screen
        if (json.empty() || json == "false" || strtod(json.c_str(), nullptr) == 0) continue;
        b.lastKeep = now;
        std::weak_ptr<int> alive = alive_;
        uint32_t gen = gen_;
        size_t index = b.index;
        // The next waits for this one's answer, as a hold's repeats do:
        // through a slow gateway they would pile up past its maxPending, and
        // the write that stops the motor be refused.
        b.keeping = client_.set(b.item->path, json, [this, alive, gen, index](Status s, JsonVariantConst) {
            if (alive.expired() || gen != gen_) return;
            bound_[index]->keeping = false;
            if (s != Status::Ok) bound_[index]->stalled = true;
        });
    }
}

}  // namespace tesserui

#endif
