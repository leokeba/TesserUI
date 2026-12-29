// Access levels and signing in (section 7.4), and the node's menu (section
// 6.7): what a node says of this client, and what the page and its header do
// with it.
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
        using Walk = std::function<void(JsonObjectConst, const std::string&, model::Access)>;
        Walk walk = [&](JsonObjectConst o, const std::string& at, model::Access above) {
            if (const char* access = o["access"]) above = model::higher(above, model::parseAccess(access));
            for (JsonPairConst kv : o["children"].as<JsonObjectConst>()) {
                JsonObjectConst c = kv.value();
                std::string p = model::joinPath(at, kv.key().c_str());
                const char* type = c["type"];
                const char* auth = c["ui"]["auth"];
                if (type && strcmp(type, "object") == 0) {
                    walk(c, p, above);
                } else if (type && strcmp(type, "action") == 0) {
                    const char* placement = c["ui"]["placement"];
                    if (auth && strcmp(auth, "login") == 0) a->login = p;
                    if (auth && strcmp(auth, "whoami") == 0) a->whoami = p;
                    if (placement && strcmp(placement, "node") == 0) a->actions.push_back({p, above});
                }
            }
        };
        a->actions.clear();
        walk(body.as<JsonObjectConst>(), root, model::Access::None);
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
    updateHeader();
    access_.ask(nodeRoot());
}

namespace {

const char* levelShown(const lcd::NodeAccess::Node& n) {
    bool in = n.level == model::Access::User || n.level == model::Access::Admin;
    return in ? model::toString(n.level) : nullptr;
}

}  // namespace

// The header's buttons: "Sign in", or the level once known above public, and
// the node's menu. A narrow screen has room for one beside the title: the
// menu, which has the other then.
void LvglUi::updateHeader() {
    if (!signIn_) return;
    const lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    bool login = a && !a->login.empty();
    bool menu = a && (!a->actions.empty() || (login && narrow()));
    bool signIn = login && !narrow();
    lv_obj_set_hidden(signIn_, !signIn);
    focus_.header(signIn_, signIn);
    lv_obj_set_hidden(nodeButton_, !menu);
    focus_.header(nodeButton_, menu);
    if (!signIn) return;
    const char* level = levelShown(*a);
    setLabel(lv_obj_get_child(signIn_, 0), level ? level : "Sign in");
}

bool LvglUi::narrow() const { return lv_display_get_horizontal_resolution(display_) < 300; }

void LvglUi::openActions() {
    if (!route_.empty() && route_.back().actions) {
        back();
        return;
    }
    std::string node = nodeRoot();
    Route r = Route::to(node, node == root_ ? std::string() : node);
    r.actions = true;
    r.title = node == root_ ? rootLabel_ : node.substr(node.rfind('/') + 1);
    route_.push_back(std::move(r));
    requestShow();
}

// The node's menu, as a page: each action's schema read in turn, then a
// button for each, as on its own page.
void LvglUi::showActions(size_t next) {
    const lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    if (a && next < a->actions.size()) {
        lcd::NodeAccess::Node::Action found = a->actions[next];
        schema(found.path, 2, [this, next, found](Status s, JsonVariantConst body) {
            if (s == Status::Ok) {
                Item item = model::buildLeaf(found.path.substr(found.path.rfind('/') + 1), found.path, body.as<JsonObjectConst>(),
                                             model::parentPath(found.path), nodeRoot(), found.above);
                if (!item.hidden) page_.actions.push_back(std::move(item));
            }
            showActions(next + 1);
        });
        return;
    }
    loading_ = false;
    lv_obj_clean(content_);
    // None of the node's values come with this page: those its actions'
    // conditions follow are watched.
    page_.path = nodeRoot();
    page_.hasKeys = true;
    if (a && !a->login.empty() && narrow()) {
        const char* level = levelShown(*a);
        lv_obj_t* b = button(content_, level ? std::string("Signed in: ") + level : std::string("Sign in"), "", "lock");
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_add_event_cb(b, [](lv_event_t* e) { static_cast<LvglUi*>(lv_event_get_user_data(e))->accountTapped(); }, LV_EVENT_CLICKED, this);
        focusable(b);
    } else if (page_.actions.empty()) {
        message("Nothing to show here.", false);
    }
    for (const Item& item : page_.actions) action(content_, item);
    focus_.first();
    filled(0);
    syncAll();
    watchOutside();
    watchNode();
}

// Signed in, with a way out (onSignOut): signs out, after asking. Else the
// login.
void LvglUi::accountTapped() {
    const lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    if (!a) return;
    if (!onSignOut_ || !levelShown(*a)) {
        openSignIn();
        return;
    }
    ask("Sign out?", [this, root = nodeRoot()] {
        lcd::NodeAccess::Node* n = access_.find(root);
        if (!n) return;
        onSignOut_(root, n->device);
        toast("Signed out", model::Toast::Ok);
        n->level = model::Access::None;
        // As after signing in: what the node shows depends on the level.
        access_.askLevel(root);
        if (!route_.empty() && route_.back().actions) route_.pop_back();
        if (root == root_) refreshMenu();
        requestShow();
    });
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
    if (!route_.empty() && route_.back().actions) route_.pop_back();
    if (root == root_) refreshMenu();
    requestShow();
}

}  // namespace tesserui

#endif
