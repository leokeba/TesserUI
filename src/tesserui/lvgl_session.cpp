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
    for (auto& b : bound_) conditions(*b);
}

// Keep-alives (section 7.4): a value other than 0 or false with ui.keepalive
// is re-sent every `keepalive` ms while shown, connected and enabled, so a
// device's dead-man timer keeps it; a refusal stops it until the next edit.
void LvglUi::keepAlive(uint32_t now) {
    if (offline_ || !online_) return;
    for (auto& bp : bound_) {
        Bound& b = *bp;
        if (!b.item || !b.item->keepalive || b.stalled || b.unsent || b.keeping || b.pending > 0 || b.draft || b.forAction || !b.control) continue;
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
