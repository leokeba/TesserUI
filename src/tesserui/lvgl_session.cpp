// What a page depends on besides its values: access levels and signing in
// (section 7.4), choices, values outside the page, a node's online state,
// keep-alives.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

LvglUi::NodeAuth* LvglUi::authOf(const std::string& root) {
    for (NodeAuth& a : auth_) {
        if (a.root == root) return &a;
    }
    return nullptr;
}

bool LvglUi::allowed(const Item& item) const {
    std::string root = view_ ? rootOf(item.path) : nodeRoot();
    if (root.empty()) root = root_;
    for (const NodeAuth& a : auth_) {
        if (a.root != root) continue;
        // Unknown level: nothing disabled; the node's refusals still apply.
        if (a.level == model::Access::None || item.access == model::Access::None) return true;
        return item.access <= a.level;
    }
    return true;
}

// The node's login and whoami actions, from its schema (the root's,
// a level deeper than the menu's), then its level for this client.
void LvglUi::ensureAuth() {
    std::string root = nodeRoot();
    NodeAuth* a = authOf(root);
    if (!a) {
        auth_.push_back(NodeAuth());
        a = &auth_.back();
        a->root = root;
    }
    updateSignIn();
    if (a->asked) return;
    a->asked = true;
    discoverAuth(root, 3);
}

void LvglUi::discoverAuth(const std::string& root, int depth) {
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = depth;
    std::weak_ptr<int> alive = alive_;
    client_.get(root, [this, alive, root, depth](Status s, JsonVariantConst body) {
        if (alive.expired()) return;
        const char* reason = body["reason"];
        if ((s == Status::TooLarge || (s == Status::Busy && reason && strcmp(reason, "low_memory") == 0)) && depth > 1) {
            discoverAuth(root, depth - 1);
            return;
        }
        NodeAuth* a = authOf(root);
        if (!a) return;
        if (s != Status::Ok) {
            a->asked = false;  // tried again on the next screen
            return;
        }
        std::function<void(JsonObjectConst, const std::string&)> walk = [&](JsonObjectConst o, const std::string& at) {
            for (JsonPairConst kv : o["children"].as<JsonObjectConst>()) {
                JsonObjectConst c = kv.value();
                std::string p = model::joinPath(at, kv.key().c_str());
                const char* type = c["type"];
                const char* auth = c["ui"]["auth"];
                if (type && strcmp(type, "object") == 0) {
                    walk(c, p);
                } else if (type && strcmp(type, "action") == 0 && auth) {
                    if (strcmp(auth, "login") == 0) a->login = p;
                    if (strcmp(auth, "whoami") == 0) a->whoami = p;
                }
            }
        };
        walk(body.as<JsonObjectConst>(), root);
        updateSignIn();
        askLevel(root);
    }, q);
}

void LvglUi::askLevel(const std::string& root) {
    NodeAuth* a = authOf(root);
    if (!a || a->whoami.empty()) return;
    std::weak_ptr<int> alive = alive_;
    client_.set(a->whoami, "null", [this, alive, root](Status s, JsonVariantConst body) {
        if (alive.expired() || s != Status::Ok) return;
        NodeAuth* n = authOf(root);
        if (!n) return;
        // A level, or {"access": level}.
        const char* level = body.is<const char*>() ? body.as<const char*>() : body["access"].as<const char*>();
        n->level = level ? model::parseAccess(level) : model::Access::None;
        updateSignIn();
        for (auto& b : bound_) conditions(*b);
    });
}

// The header's button: "Sign in", or the level once known above public.
void LvglUi::updateSignIn() {
    if (!signIn_) return;
    NodeAuth* a = authOf(nodeRoot());
    bool show = a && !a->login.empty();
    lv_obj_set_hidden(signIn_, !show);
    if (useGroup_) {
        if (show) {
            lv_group_add_obj(group_, signIn_);
            outline(signIn_);
        } else {
            lv_group_remove_obj(signIn_);
        }
    }
    if (!show) return;
    bool in = a->level == model::Access::User || a->level == model::Access::Admin;
    setLabel(lv_obj_get_child(signIn_, 0), in ? model::toString(a->level) : "Sign in");
}

// A login action's reply: the token, as a string or {"token", "access"}.
void LvglUi::signedIn(const Item& action, JsonVariantConst reply) {
    std::string root = nodeRoot();
    NodeAuth* a = authOf(root);
    const char* token = reply.is<const char*>() ? reply.as<const char*>() : reply["token"].as<const char*>();
    if (!token || !*token) {
        toast(action.label + ": no token in the reply", true);
        return;
    }
    if (onSignIn_) onSignIn_(root, a ? a->device : std::string(), token);
    const char* level = reply["access"];
    if (a && level) a->level = model::parseAccess(level);
    toast("Signed in", model::Toast::Ok);
    // What the node shows depends on the level: read it again, from where
    // the user was.
    if (a) askLevel(root);
    if (!route_.empty() && route_.back().signIn) route_.pop_back();
    if (root == root_) refreshMenu();
    requestShow();
}

// A select whose choices are a keyed list's keys, or an object's children
// (the nodes under /peers), after its fixed ones (ui.optionsExtra).
void LvglUi::loadChoices(Bound& b) {
    std::string from = b.item->optionsFrom;
    size_t index = b.index;
    uint32_t gen = gen_;
    std::weak_ptr<int> alive = alive_;
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = 1;
    client_.get(from, [this, alive, gen, index, from](Status s, JsonVariantConst schema) {
        if (alive.expired() || gen != gen_ || s != Status::Ok) return;
        auto done = [this, index](std::vector<model::Option> found) {
            Bound& bb = *bound_[index];
            bb.choices = bb.item->options;
            for (model::Option& o : found) bb.choices.push_back(std::move(o));
            bb.hasChoices = true;
            std::string options;
            for (const model::Option& o : bb.choices) {
                if (!options.empty()) options += '\n';
                options += o.label;
            }
            lv_dropdown_set_options(bb.control, fit(options).c_str());
            bb.shown.clear();
            sync(bb);
        };
        const char* type = schema["type"];
        const char* key = schema["key"];
        if (type && strcmp(type, "list") == 0 && key) {
            std::string k = key;
            // The row's schema, for the units of ui.optionsLabel's fields: kept
            // for the list's answer, which comes later.
            auto rowSchema = std::make_shared<JsonDocument>();
            rowSchema->set(schema["items"]);
            const Item& item = *bound_[index]->item;
            std::vector<std::string> fields = item.optionsLabel;
            // ui.optionsWhere: the value the page holds now (only a value on this
            // page is known here; the LCD narrows when the page loads, not live).
            std::string whereField = item.optionsWhereField;
            std::string want;
            bool filtered = false;
            if (!whereField.empty() && model::isUnder(item.optionsWherePath, page_.path)) {
                if (const char* t = valueAt(item.optionsWherePath).as<const char*>()) {
                    want = t;
                    filtered = true;
                }
            }
            client_.get(from, [this, alive, gen, done, k, fields, rowSchema, whereField, want, filtered](Status st, JsonVariantConst list) {
                if (alive.expired() || gen != gen_ || st != Status::Ok) return;
                std::vector<model::Option> found;
                for (JsonVariantConst e : list.as<JsonArrayConst>()) {
                    const char* v = e[k];
                    if (!v) continue;
                    if (filtered) {
                        const char* rowValue = e[whereField];
                        if (!rowValue || want != rowValue) continue;
                    }
                    found.push_back({v, model::choiceLabel(v, e.as<JsonObjectConst>(), fields, rowSchema->as<JsonObjectConst>())});
                }
                done(std::move(found));
            });
            return;
        }
        const Item& item = *bound_[index]->item;
        std::vector<model::Option> found;
        for (JsonPairConst kv : schema["children"].as<JsonObjectConst>()) {
            JsonObjectConst c = kv.value();
            std::string value = kv.key().c_str();
            if (!item.optionsValue.empty()) {
                // A field of the child's schema: a remote node's "id".
                const char* v = c[item.optionsValue];
                if (!v) continue;
                value = v;
            }
            std::string label = kv.key().c_str();
            if (c["online"].is<bool>() && !c["online"].as<bool>()) label += " (offline)";
            found.push_back({value, label});
        }
        done(std::move(found));
    }, q);
}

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
        if (NodeAuth* a = authOf(root)) {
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
