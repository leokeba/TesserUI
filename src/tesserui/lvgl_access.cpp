// Access levels and signing in (section 7.4): what a node says of this
// client, and what the page and its header do with it.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace lcd {

NodeAccess::Node* NodeAccess::find(std::string_view root) {
    for (Node& n : nodes_) {
        if (n.root == root) return &n;
    }
    return nullptr;
}

bool NodeAccess::allows(std::string_view root, model::Access access) const {
    const Node* n = find(root);
    if (!n || n->level == model::Access::None || access == model::Access::None) return true;
    return access <= n->level;
}

void NodeAccess::ask(const std::string& root) {
    Node* n = find(root);
    if (!n) {
        nodes_.push_back(Node());
        n = &nodes_.back();
        n->root = root;
    }
    if (n->asked) return;
    n->asked = true;
    discover(root, 3);  // the root's schema, a level deeper than the menu's
}

void NodeAccess::discover(const std::string& root, int depth) {
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = depth;
    std::weak_ptr<int> alive = alive_;
    client_.get(root, [this, alive, root, depth](tesser::Status s, JsonVariantConst body) {
        if (alive.expired()) return;
        const char* reason = body["reason"];
        if ((s == tesser::Status::TooLarge || (s == tesser::Status::Busy && reason && strcmp(reason, "low_memory") == 0)) && depth > 1) {
            discover(root, depth - 1);
            return;
        }
        Node* a = find(root);
        if (!a) return;
        if (s != tesser::Status::Ok) {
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
        if (changed_) changed_();
        askLevel(root);
    }, q);
}

void NodeAccess::askLevel(const std::string& root) {
    Node* a = find(root);
    if (!a || a->whoami.empty()) return;
    std::weak_ptr<int> alive = alive_;
    client_.set(a->whoami, "null", [this, alive, root](tesser::Status s, JsonVariantConst body) {
        if (alive.expired() || s != tesser::Status::Ok) return;
        Node* n = find(root);
        if (!n) return;
        // A level, or {"access": level}.
        const char* level = body.is<const char*>() ? body.as<const char*>() : body["access"].as<const char*>();
        n->level = level ? model::parseAccess(level) : model::Access::None;
        if (changed_) changed_();
    });
}

}  // namespace lcd

bool LvglUi::allowed(const Item& item) const {
    std::string root = view_ ? rootOf(item.path) : nodeRoot();
    return access_.allows(root.empty() ? root_ : root, item.access);
}

void LvglUi::ensureAuth() {
    updateSignIn();
    access_.ask(nodeRoot());
}

// The header's button: "Sign in", or the level once known above public.
void LvglUi::updateSignIn() {
    if (!signIn_) return;
    lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    bool show = a && !a->login.empty();
    lv_obj_set_hidden(signIn_, !show);
    focus_.header(signIn_, show);
    if (!show) return;
    bool in = a->level == model::Access::User || a->level == model::Access::Admin;
    setLabel(lv_obj_get_child(signIn_, 0), in ? model::toString(a->level) : "Sign in");
}

// The login action's fields and its button (TesserKIT hides it), as a page.
void LvglUi::openSignIn() {
    const lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    if (!a || a->login.empty()) return;
    std::string root = nodeRoot() == root_ ? std::string() : nodeRoot();
    Route r = Route::to(a->login, root);
    r.signIn = true;
    r.title = "Sign in";
    route_.push_back(std::move(r));
    requestShow();
}

// A login action's reply: the token, as a string or {"token", "access"}.
void LvglUi::signedIn(const Item& action, JsonVariantConst reply) {
    std::string root = nodeRoot();
    lcd::NodeAccess::Node* a = access_.find(root);
    const char* token = reply.is<const char*>() ? reply.as<const char*>() : reply["token"].as<const char*>();
    if (!token || !*token) {
        toast(action.label + ": no token in the reply");
        return;
    }
    if (onSignIn_) onSignIn_(root, a ? a->device : std::string(), token);
    const char* level = reply["access"];
    if (a && level) a->level = model::parseAccess(level);
    toast("Signed in", model::Toast::Ok);
    // What the node shows depends on the level: read it again, from where
    // the user was.
    if (a) access_.askLevel(root);
    if (!route_.empty() && route_.back().signIn) route_.pop_back();
    if (root == root_) refreshMenu();
    requestShow();
}

}  // namespace tesserui

#endif
