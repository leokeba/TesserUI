// Where the UI is: the menu, pages, views (section 8), the way back, and
// the events of the node shown (section 7.8).
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

void summariesIn(const std::vector<Item>& items, std::vector<std::string>& out) {
    for (const Item& i : items) {
        if (i.kind == ItemKind::Link && !i.summary.empty()) out.push_back(i.summary);
        if (i.kind == ItemKind::Section) {
            summariesIn(i.items, out);
            summariesIn(i.advancedItems, out);
        }
    }
}

// Links' summaries (ui.summary) are read by the page's own subscription: its
// keys and depth reach them, as on the web.
void reachSummaries(model::Page& page) {
    std::vector<std::string> sums;
    summariesIn(page.cards, sums);
    size_t n = segmentsOf(page.path).size();
    for (const std::string& sum : sums) {
        std::vector<std::string_view> seg = segmentsOf(sum);
        if (!model::isUnder(sum, page.path) || seg.size() <= n) continue;
        int below = static_cast<int>(seg.size() - n);
        if (page.depth >= 0 && below > page.depth) page.depth = below;
        if (!page.hasKeys) continue;
        bool listed = false;
        std::string_view keys = page.keys;
        while (!keys.empty() && !listed) {
            size_t comma = keys.find(',');
            listed = keys.substr(0, comma) == seg[n];
            keys = comma == std::string_view::npos ? std::string_view() : keys.substr(comma + 1);
        }
        if (listed) continue;
        if (!page.keys.empty()) page.keys += ',';
        page.keys += seg[n];
    }
}

}  // namespace

void LvglUi::begin(std::string_view root) {
    root_ = std::string(root.empty() ? "/" : root);
    chrome();
    loadRoot();
}

// A schema read that asks for less when the reply wouldn't fit: over NowTP
// replies are capped at 16 KB, and a node short of memory refuses a large
// one (section 7.2).
void LvglUi::schema(const std::string& path, int depth, SchemaHandler done) {
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = depth;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.get(
        path,
        [this, alive, gen, path, depth, done](Status s, JsonVariantConst body) {
            if (alive.expired() || gen != gen_) return;
            const char* reason = body["reason"];
            bool smaller = s == Status::TooLarge || (s == Status::Busy && reason && strcmp(reason, "low_memory") == 0);
            if (smaller && depth > 1) {
                schema(path, depth - 1, done);
                return;
            }
            if (s == Status::Timeout) {
                connection(false);
            } else if (s == Status::Ok) {
                connection(true);
            }
            done(s, body);
        },
        q);
    if (!sent) done(Status::Internal, JsonVariantConst());
}

void LvglUi::failed(const char* what, Status s, JsonVariantConst body) {
    loading_ = false;
    lv_obj_clean(content_);
    const char* msg = body["message"];
    std::string t = what;
    t += msg ? msg : s == Status::Timeout ? "no answer" : tesser::toString(s);
    message(t.c_str(), true);
}

void LvglUi::loadRoot() {
    clearPage();
    setTitle("");
    message("Loading...", false);
    loading_ = true;
    // The menu: the root's children, and theirs for sub-entries.
    schema(root_, 2, [this](Status s, JsonVariantConst body) {
        loading_ = false;
        if (s != Status::Ok) {
            failed("The node doesn't answer: ", s, body);
            return;
        }
        JsonObjectConst sch = body;
        const char* label = sch["label"];
        rootLabel_ = label ? label : "Device";
        menu_ = model::buildMenu(sch, root_);
        views_.clear();
        if (sch["children"]["_ui"].isNull()) {
            rootRead();
            return;
        }
        // Its views come first (section 8).
        readViews(root_, 0, [this](std::vector<model::MenuEntry> found) {
            views_ = std::move(found);
            menu_.insert(menu_.begin(), views_.begin(), views_.end());
            rootRead();
        });
    });
}

void LvglUi::rootRead() {
    rootLoaded_ = true;
    route_.clear();
    // A single entry is the start page itself.
    menuShown_ = entries(menu_) > 1;
    if (!menuShown_) route_.push_back(Route::to(only(menu_, root_), ""));
    show();
}

void LvglUi::readViews(const std::string& node, int attempt, std::function<void(std::vector<model::MenuEntry>)> done) {
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.get(model::joinPath(node, "_ui"), [this, alive, gen, node, attempt, done](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        if ((s != Status::Busy && s != Status::Timeout) || attempt >= 4) {
            done(s == Status::Ok ? model::viewEntries(body, node) : std::vector<model::MenuEntry>());
            return;
        }
        viewRetry_ = [this, node, attempt, done] { readViews(node, attempt + 1, done); };
        viewTimer_ = lv_timer_create(
            [](lv_timer_t* t) {
                LvglUi* ui = static_cast<LvglUi*>(lv_timer_get_user_data(t));
                lv_timer_delete(t);
                ui->viewTimer_ = nullptr;
                std::function<void()> retry;
                retry.swap(ui->viewRetry_);
                retry();
            },
            500u << attempt, this);
    });
    if (!sent) done({});
}

size_t LvglUi::entries(const std::vector<model::MenuEntry>& menu) {
    size_t n = 0;
    for (const model::MenuEntry& e : menu) n += e.path.empty() ? e.children.size() : 1;
    return n;
}

// The page a menu of at most one entry stands for.
std::string LvglUi::only(const std::vector<model::MenuEntry>& menu, const std::string& home) {
    if (menu.empty()) return home;
    if (!menu[0].path.empty()) return menu[0].path;
    return menu[0].children.empty() ? home : menu[0].children[0].path;
}

void LvglUi::open(std::string_view path, std::string_view root) {
    Route r = Route::to(std::string(path), std::string(root));
    // A remote node's root: its own menu.
    if (!r.root.empty() && r.path == r.root && r.root != root_) r.menu = true;
    route_.push_back(std::move(r));
    requestShow();
}

void LvglUi::back() {
    size_t floor = menuShown_ ? 0 : 1;
    if (route_.size() <= floor) return;
    route_.pop_back();
    requestShow();
}

void LvglUi::onShow(void* user) {
    LvglUi* ui = static_cast<LvglUi*>(user);
    ui->showPending_ = false;
    if (ui->rootLoaded_) {
        ui->show();
    } else {
        ui->loadRoot();
    }
}

void LvglUi::requestShow() {
    if (showPending_) return;
    showPending_ = lv_async_call(onShow, this) == LV_RESULT_OK;
}

void LvglUi::show() {
    if (route_.empty()) {
        showMenu();
    } else if (route_.back().menu) {
        showNodeMenu();
    } else {
        showPage();
    }
}

void LvglUi::clearPage() {
    unsubscribe();
    gen_++;
    hideKeyboard();
    question_.drop();
    if (menuTimer_) lv_timer_delete(menuTimer_);
    menuTimer_ = nullptr;
    if (viewTimer_) lv_timer_delete(viewTimer_);
    viewTimer_ = nullptr;
    viewRetry_ = nullptr;
    watching_ = false;
    clearContent();
    if (content_) lv_obj_scroll_to_y(content_, 0, LV_ANIM_OFF);
    page_ = model::Page();
    view_.reset();
    remotes_.clear();
    values_.clear();
    hasValues_ = false;
    loading_ = false;
    drafts_.clear();
    drafting_ = 0;
    watch_.path.clear();
    watch_.values.clear();
    watch_.has = false;
    stubPath_.clear();
    if (offline_) setOffline(false);
    skip_ = nullptr;
    listValue_.clear();
    elementSchema_.clear();
    listEditable_ = false;
    listOrdered_ = false;
    moving_ = false;
    shown_.clear();
    away_.clear();
    missing_.clear();
    redraw_ = false;
    if (stubTimer_) lv_timer_delete(stubTimer_);
    stubTimer_ = nullptr;
    drawTitle();
}

// The buttons go: one held, or whose release is to be sent again, is released
// first (section 7.4), or the device would stop only at its timeout.
void LvglUi::endHolds() {
    for (auto& b : bound_) {
        if (!b->hold && !b->release) continue;
        if (b->hold) lv_timer_delete(b->hold);
        if (b->release) lv_timer_delete(b->release);
        b->hold = nullptr;
        b->release = nullptr;
        if (!offlineAt(b->item->path)) client_.set(b->item->path, "false", [](Status, JsonVariantConst) {});
    }
}

void LvglUi::clearContent() {
    endHolds();
    if (content_) lv_obj_clean(content_);
    focus_.clear();
    retry_ = nullptr;
    bound_.clear();
    follows_.clear();
    folds_.clear();
    cut_ = false;
    logs_.clear();
    moveUp_ = moveDown_ = place_ = remove_ = removeWhy_ = nullptr;
}

void LvglUi::drawMenu(const std::vector<model::MenuEntry>& menu, const std::string& home, const std::string& root) {
    auto entry = [this, &home, &root](lv_obj_t* parent, const model::MenuEntry& e, bool sub) {
        lv_obj_t* b = lv_button_create(parent);
        lv_obj_set_size(b, LV_PCT(100), m_.entry);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_left(b, sub ? 24 : 10, 0);
        lv_obj_set_style_pad_column(b, 8, 0);
        // Rows of a list rather than call-to-action buttons.
        lv_obj_set_style_bg_color(b, lv_color_hex(sub ? 0x24272b : 0x2c3036), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x3b4048), LV_STATE_PRESSED);
        lv_obj_set_style_shadow_width(b, 0, 0);
        if (!e.icon.empty()) icon(b, e.icon);
        label(b, e.label, true);
        if (e.remote) dot(b, e.online);
        lv_obj_t* chevron = lv_label_create(b);
        setLabel(chevron, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(chevron, lv_palette_main(LV_PALETTE_BLUE), 0);
        auto bound = std::make_unique<Bound>();
        bound->ui = this;
        bound->index = bound_.size();
        bound->widget = Widget::Link;
        bound->control = b;
        if (e.path == home) {
            bound->target = Route::to(e.path, root, false, true);  // Status: the node's own values
        } else if (e.remote) {
            bound->target = Route::to(e.path, e.path, true);
        } else {
            bound->target = Route::to(e.path, root);
        }
        if (!e.remote) bound->target.above = e.access;
        lv_obj_add_event_cb(b, onEvent, LV_EVENT_CLICKED, bound.get());
        focusable(b);
        bound_.push_back(std::move(bound));
    };
    // Entries, each followed by its sub-entries; a ui.group heading by the
    // entries it gathers.
    std::function<void(const std::vector<model::MenuEntry>&, bool)> draw;
    draw = [&](const std::vector<model::MenuEntry>& list, bool sub) {
        for (const model::MenuEntry& e : list) {
            if (e.path.empty()) {
                lv_obj_t* h = label(content_, e.label, false);
                lv_obj_set_style_text_opa(h, LV_OPA_70, 0);
                if (sub) lv_obj_set_style_pad_left(h, 24, 0);
                draw(e.children, sub);
                continue;
            }
            entry(content_, e, sub);
            draw(e.children, true);
        }
    };
    draw(menu, false);
    if (menu.empty()) message("Nothing to show here.", false);
    focus_.first();
}

void LvglUi::showMenu() {
    clearPage();
    ensureEvents();
    ensureAuth();
    setTitle(rootLabel_);
    drawMenu(menu_, root_, "");
    // Live: nodes come and go under a gateway. A stub's change is a null in
    // a notification of its parent (section 7.3): read the menu again then.
    tesser::Query q;
    q.depth = 2;
    q.interval = 1000;
    q.events = false;  // the events subscription's
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    subscribed_ = root_;
    watching_ = true;
    bool sent = client_.subscribe(
        root_,
        [this, alive, gen](Status s, JsonVariantConst) {
            if (alive.expired() || gen != gen_ || s == Status::Ok) return;
            // No subscription: read it every 10 s instead.
            subscribed_.clear();
            menuTimer_ = lv_timer_create(
                [](lv_timer_t* t) { static_cast<LvglUi*>(lv_timer_get_user_data(t))->refreshMenu(); }, 10000, this);
        },
        q);
    if (!sent) subscribed_.clear();
    refreshMenu();  // what changed since it was read
}

void LvglUi::refreshMenu() {
    if (refreshing_) return;
    refreshing_ = true;
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = 2;
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.get(
        root_,
        [this, alive, gen](Status s, JsonVariantConst body) {
            if (alive.expired()) return;
            refreshing_ = false;
            if (s != Status::Ok) return;
            std::vector<model::MenuEntry> fresh = model::buildMenu(body, root_);
            fresh.insert(fresh.begin(), views_.begin(), views_.end());
            const char* label = body["label"];
            rootLabel_ = label ? label : "Device";
            if (!same(fresh, menu_)) {
                menu_ = std::move(fresh);
                if (gen == gen_ && route_.empty()) {
                    // Drawn again where it was scrolled to.
                    int32_t y = lv_obj_get_scroll_y(content_);
                    clearContent();
                    drawMenu(menu_, root_, "");
                    lv_obj_update_layout(content_);
                    lv_obj_scroll_to_y(content_, y, LV_ANIM_OFF);
                }
            }
            if (gen == gen_ && route_.empty()) setTitle(rootLabel_);
        },
        q);
    if (!sent) refreshing_ = false;
}

bool LvglUi::same(const std::vector<model::MenuEntry>& a, const std::vector<model::MenuEntry>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i].label != b[i].label || a[i].path != b[i].path || a[i].online != b[i].online ||
            a[i].remote != b[i].remote || !same(a[i].children, b[i].children)) {
            return false;
        }
    }
    return true;
}

// A remote node's menu: its own entries, read through the gateway.
void LvglUi::showNodeMenu() {
    clearPage();
    ensureEvents();
    ensureAuth();
    Route r = route_.back();
    std::string_view name = r.path;
    name = name.substr(name.rfind('/') + 1);
    setTitle(std::string(name));
    message("Loading...", false);
    loading_ = true;
    schema(r.path, 2, [this, r](Status s, JsonVariantConst body) {
        if (s != Status::Ok) {
            failed("The node doesn't answer: ", s, body);
            return;
        }
        std::vector<model::MenuEntry> menu = model::buildMenu(body, r.path);
        const char* label = body["label"];
        if (label) setTitle(label);
        auto draw = [this, r](const std::vector<model::MenuEntry>& all) {
            loading_ = false;
            if (entries(all) <= 1) {
                // One entry: the node's page itself, in the menu's place.
                route_.back() = Route::to(only(all, r.path), r.path);
                show();
                return;
            }
            lv_obj_clean(content_);
            drawMenu(all, r.path, r.path);
        };
        if (body["children"]["_ui"].isNull()) {
            draw(menu);
            return;
        }
        readViews(r.path, 0, [menu, draw](std::vector<model::MenuEntry> all) {
            all.insert(all.end(), menu.begin(), menu.end());
            draw(all);
        });
    });
}

void LvglUi::showPage() {
    clearPage();
    ensureEvents();
    ensureAuth();
    Route r = route_.back();
    std::string_view last = r.path;
    size_t slash = last.rfind('/');
    if (slash != std::string_view::npos) last = last.substr(slash + 1);
    setTitle(!r.title.empty() ? r.title : last.empty() ? rootLabel_ : model::humanize(last));
    message("Loading...", false);
    loading_ = true;
    if (r.actions) {
        showActions();
        return;
    }
    if (!r.suggest.empty()) {
        showSuggestions();
        return;
    }
    std::string node, id;
    if (r.list.empty() && !r.signIn && model::viewPath(r.path, node, id)) {
        showView(node, id);
        return;
    }
    // An element's page is built from its list's schema: the element's is
    // its items.
    schema(r.list.empty() ? r.path : r.list, 3, [this, r](Status s, JsonVariantConst reply) {
        if (s != Status::Ok) {
            failed("Couldn't read the page: ", s, reply);
            return;
        }
        lv_obj_clean(content_);
        std::string root = r.root.empty() ? root_ : r.root;
        if (r.signIn) {
            // One card: the login action, its argument's fields.
            page_ = model::Page();
            page_.path = model::parentPath(r.path);
            page_.label = r.title;
            Item card;
            card.kind = ItemKind::Section;
            card.schemaType = NodeType::Object;
            card.path = page_.path;
            card.level = 1;
            Item login = model::buildLeaf(r.path.substr(r.path.rfind('/') + 1), r.path, reply, page_.path, root, r.above);
            login.hidden = false;
            login.advanced = false;
            card.items.push_back(std::move(login));
            page_.cards.push_back(std::move(card));
            setTitle(r.title);
            lv_obj_t* body = this->card(page_.cards[0]);
            items(body, page_.cards[0].items);
            focus_.first();
            loading_ = false;
            return;
        }
        if (!r.list.empty()) {
            JsonObjectConst items = reply["items"];
            if (items.isNull()) {
                failed("Couldn't read the element: ", Status::NotFound, JsonVariantConst());
                return;
            }
            elementSchema_.set(items);
            listEditable_ = reply["writable"].as<bool>() && !reply["fixed"].as<bool>();
            // An indexed list doesn't move: its rows' fields nobody can write
            // would stay behind.
            listOrdered_ = reply["writable"].as<bool>() && reply["ui"]["reorder"].as<bool>() && (r.scalar || !r.keyField.empty());
            if (r.scalar) {
                // An array's element: one value, of the items' type.
                JsonDocument column;
                column.set(items);
                if (column["type"].isNull()) column["type"] = "number";
                column["writable"] = reply["writable"].as<bool>();
                page_ = model::Page();
                page_.path = r.path;
                page_.described = column["description"].is<const char*>();
                Item card;
                card.kind = ItemKind::Section;
                card.schemaType = NodeType::Object;
                card.path = r.path;
                card.level = 1;
                Item value = model::buildLeaf("value", r.path, column.as<JsonObjectConst>(), r.list, root, r.above);
                value.label = "Value";
                value.described = false;  // the page's
                card.items.push_back(std::move(value));
                page_.cards.push_back(std::move(card));
            } else {
                page_ = model::buildPage(items, r.path, root, false, r.above);
            }
            page_.label = r.title;
        } else {
            page_ = model::buildPage(reply, r.path, root, r.status, r.above);
            reachSummaries(page_);
        }
        if (r.status) {
            setTitle("Status");
        } else if (!r.title.empty()) {
            setTitle(r.title);
        } else if (r.path == root_) {
            setTitle(rootLabel_);
        } else {
            setTitle(page_.label);
        }
        if (r.fresh) {
            drawFresh();
        } else {
            drawPage();
        }
    });
}

// The page's cards, once built, then its values.
void LvglUi::drawPage() {
    drawTitle();
    for (const Item& a : page_.actions) action(content_, a);
    for (const Item& c : page_.cards) {
        if (c.hidden) continue;
        // Nothing but what its list draws (ui.suggest).
        if (!c.items.empty() && !anyShown(c.items) && !anyShown(c.advancedItems)) continue;
        if (!roomFor(content_)) break;
        size_t folds = folds_.size();
        lv_obj_t* body = card(c);
        Bound& b = bind(c, lv_obj_get_parent(body) == content_ ? body : lv_obj_get_parent(body));
        b.section = true;
        if (folds_.size() == folds) section(body, c);  // else when it is opened
    }
    if (listOrdered_) moveFooter();
    if (!route_.back().list.empty() && listEditable_) removeFooter();
    if (page_.cards.empty() && page_.actions.empty()) message("Nothing to show here.", false);
    focus_.first();
    subscribe();
    filled(0);
    watchOutside();
    watchNode();
    if (view_ && nodeRoot() == root_) watchNodes();
    if (scrollTo_ && view_) {
        lv_obj_update_layout(content_);
        lv_obj_scroll_to_y(content_, scrollTo_, LV_ANIM_OFF);
    }
    scrollTo_ = 0;
}

// A view (section 8): its description, then the schema of each part, one at
// a time so that the heap never holds more than one.
void LvglUi::showView(const std::string& node, const std::string& id) {
    std::weak_ptr<int> alive = alive_;
    uint32_t gen = gen_;
    bool sent = client_.get(model::joinPath(node, "_ui"), [this, alive, gen, node, id](Status s, JsonVariantConst body) {
        if (alive.expired() || gen != gen_) return;
        if (s == Status::Timeout || s == Status::Ok) connection(s == Status::Ok);
        auto view = std::make_unique<model::View>();
        if (s == Status::Ok && !model::readView(body, node, id, *view)) s = Status::NotFound;
        if (s != Status::Ok) {
            failed("Couldn't read the page: ", s, s == Status::NotFound ? JsonVariantConst() : body);
            return;
        }
        view_ = std::move(view);
        viewAt_ = 0;
        page_ = model::Page();
        page_.path = node;  // paths are the node's, or its peers' behind it
        page_.label = view_->label;
        setTitle(view_->label);
        if (node == root_) {
            std::function<void(const std::vector<model::MenuEntry>&)> gather;
            gather = [&](const std::vector<model::MenuEntry>& list) {
                for (const model::MenuEntry& e : list) {
                    if (e.remote) remotes_.push_back(e.path);
                    gather(e.children);
                }
            };
            gather(menu_);
        }
        nextPart();
    });
    if (!sent) failed("Couldn't read the page: ", Status::Internal, JsonVariantConst());
}

void LvglUi::nextPart() {
    while (viewAt_ < view_->parts.size()) {
        const model::ViewPart& part = view_->parts[viewAt_];
        if (part.kind == model::ViewPart::Kind::Text || part.kind == model::ViewPart::Kind::Link) {
            std::string root = rootOf(part.path);
            model::addViewPart(page_, *view_, viewAt_++, JsonObjectConst(), root.empty() ? root_ : root);
            continue;
        }
        // Short of memory: what there is, and drawPage() says so.
        if (tesser::freeHeap() < kBuildReserve) break;
        bool each = part.kind == model::ViewPart::Kind::Each;
        schema(part.path, each ? 1 : 3, [this, each](Status s, JsonVariantConst body) {
            JsonObjectConst sch = s == Status::Ok ? body.as<JsonObjectConst>() : JsonObjectConst();
            if (s != Status::Ok) missing_.push_back(rootOf(view_->parts[viewAt_].path));
            if (each) {
                model::expandEach(*view_, viewAt_, sch, remotes_);
            } else {
                std::string root = rootOf(view_->parts[viewAt_].path);
                model::addViewPart(page_, *view_, viewAt_++, sch, root.empty() ? root_ : root);
            }
            nextPart();
        });
        return;
    }
    lv_obj_clean(content_);
    drawPage();
}

std::string LvglUi::rootOf(std::string_view path) const {
    const std::string& root = route_.back().root;
    if (!view_) return root;
    std::string found = root;
    for (const std::string& r : remotes_) {
        if (r.size() > found.size() && model::isUnder(path, r)) found = r;
    }
    return found;
}

// The node the open screen belongs to: this one, or a peer behind it.
std::string LvglUi::nodeRoot() const {
    if (route_.empty() || route_.back().root.empty()) return root_;
    return route_.back().root;
}

// Events anywhere in the node, for the toasts of those with ui.toast
// (section 7.8): events only, no snapshot, kept across its pages.
void LvglUi::ensureEvents() {
    std::string wanted = nodeRoot();
    if (eventsPath_ == wanted) return;
    if (!eventsPath_.empty()) client_.unsubscribe(eventsPath_);
    eventsPath_ = wanted;
    tesser::Query q;
    q.changes = false;
    q.snapshot = false;
    q.interval = 60000;  // firmware that predates `changes`: one change a minute
    std::weak_ptr<int> alive = alive_;
    std::string path = wanted;
    bool sent = client_.subscribe(path, [this, alive, path](Status s, JsonVariantConst) {
        if (alive.expired() || s == Status::Ok) return;
        if (eventsPath_ == path) eventsPath_.clear();  // no toasts from this node; asked again on the next screen
    }, q);
    if (!sent) eventsPath_.clear();
}

void LvglUi::eventNotified(const std::string& path, JsonVariantConst body) {
    std::string payload = body.isNull() || body.isUnbound() ? std::string() : text(body);
    // The page's log widgets take their own events; one with ui.toast is
    // shown both ways.
    bool toastToo = true;
    for (auto& l : logs_) {
        if (l->path() != path) continue;
        l->append(payload);
        toastToo = l->toasts();
    }
    if (!toastToo) return;
    auto show = [this, payload](const EventInfo& info) {
        if (info.toast == model::Toast::None) return;
        toast(payload.empty() ? info.label : info.label + ": " + payload, info.toast);
    };
    for (const EventInfo& info : eventInfo_) {
        if (info.path == path) {
            show(info);
            return;
        }
    }
    // Its schema first: whether it toasts, and its label.
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = 0;
    std::weak_ptr<int> alive = alive_;
    client_.get(path, [this, alive, path, show](Status s, JsonVariantConst schema) {
        if (alive.expired() || s != Status::Ok) return;
        Item leaf = model::buildLeaf(path.substr(path.rfind('/') + 1), path, schema, model::parentPath(path));
        EventInfo info{path, leaf.toast, leaf.label};
        if (eventInfo_.size() >= 24) eventInfo_.erase(eventInfo_.begin());
        eventInfo_.push_back(info);
        show(info);
    }, q);
}

}  // namespace tesserui

#endif
