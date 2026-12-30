// The LVGL renderer (docs/DESIGN.md section 10): a node's UI on a
// touchscreen, driving the node it runs on (tesser::LocalClient) or another
// one (tesser::PeerClient). Built only when LVGL is in the build.
//
//   tesser::LocalClient client(api);
//   tesserui::LvglUi ui(client, display);   // an lv_display_t* the application set up
//   ui.begin("/");
//   for (;;) { ui.loop(); lv_timer_handler(); vTaskDelay(pdMS_TO_TICKS(5)); }
//
// Every LVGL call and every ApiClient callback runs in the task that calls
// loop(), so nothing is locked. The UI takes the client's notification
// handler (ApiClient::onNotification).
#pragma once

#if __has_include(<lvgl.h>)

#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <ArduinoJson.h>
#include <lvgl.h>

#include "tesser/client.h"
#include "tesserui/lvgl_parts.h"
#include "tesserui/model.h"

namespace tesserui {

class LvglUi {
public:
    LvglUi(tesser::ApiClient& client, lv_display_t* display);
    ~LvglUi();
    LvglUi(const LvglUi&) = delete;
    LvglUi& operator=(const LvglUi&) = delete;

    // Reads the node's schema at `root` and shows its menu (section 6.4).
    void begin(std::string_view root = "/");
    // client.process(), then the UI's own work (throttled writes). Call it
    // before lv_timer_handler(), from the same task.
    void loop();

    // Each page's focusable controls, for an encoder or a keypad: attach it
    // with lv_indev_set_group(), or let input() do it.
    lv_group_t* group() { return focus_.group(); }
    // Buttons or an encoder instead of touch (an LV_INDEV_TYPE_ENCODER or
    // KEYPAD): the UI moves it between its groups (the page, a question,
    // the keyboard). Call it before begin().
    void input(lv_indev_t* indev) { focus_.input(indev); }
    // What a back button does: leaves editing, closes a question or the
    // keyboard, else goes back a page.
    void escape();

    // A node's login action (ui.auth "login") answered with a token: what
    // the application does with it. For a remote node behind this one
    // (`node` is its path, `device` its stub's id, a MAC), the gateway
    // presents it: RemoteNode::byDevice(peers, address)->setToken(token).
    // The UI asks the node's whoami again afterwards.
    using SignInHandler = std::function<void(const std::string& node, const std::string& device, const std::string& token)>;
    void onSignIn(SignInHandler handler) { onSignIn_ = std::move(handler); }
    // What signing out does, the other way: setToken("") for a remote node.
    // With it, the header's level (or the node menu's) signs out, after
    // asking; without it, it opens the login again.
    using SignOutHandler = std::function<void(const std::string& node, const std::string& device)>;
    void onSignOut(SignOutHandler handler) { onSignOut_ = std::move(handler); }
    // The font of every text, for units beyond ASCII and degrees (µ, Ω).
    // Call it before begin().
    void font(const lv_font_t* font) { font_ = font; }

    // Opens the page at `path`, inside the node at `root` (empty: this
    // node's): what tapping an entry does. Back returns to where it was.
    void open(std::string_view path, std::string_view root = "");
    void back();
    // The open page's path; empty for the menu.
    const std::string& current() const { return route_.empty() ? empty_ : route_.back().path; }
    // Whether a schema read or the page's first values are still awaited.
    bool loading() const { return loading_; }

private:
    struct Route {
        std::string path;
        std::string root;     // the node's path; empty: this node's (begin())
        bool menu = false;    // the node's menu, not a page
        bool status = false;  // the node's own values only (its menu's Status)
        // A list's or an array's element: its page follows the list, since
        // subscriptions below a list are refused.
        std::string list;      // the list's path; empty: not an element
        std::string keyField;  // keyed lists: the field naming elements
        std::string id;        // the element's key, or its index
        bool scalar = false;   // an array's element: one value
        std::string title;
        model::Access above = model::Access::None;  // what the page's ancestors require
        bool signIn = false;  // the node's login action, drawn even when hidden
        bool actions = false;  // the node's own menu: its node-wide actions
        // Adding to a list (lvgl_adding.cpp), `keyField` naming its elements:
        model::Str suggest;  // the action whose rows are shown to pick from
        bool fresh = false;  // a new element's draft
        model::Str given;    // the rows found, or the fields a draft starts with (JSON)

        static Route to(std::string path, std::string root, bool menu = false, bool status = false) {
            Route r;
            r.path = std::move(path);
            r.root = std::move(root);
            r.menu = menu;
            r.status = status;
            return r;
        }
    };
    // A form, or an action's object argument: controls that edit a draft,
    // sent as one patch (section 7.4).
    struct Draft {
        std::string path;     // the form's object, or the action
        std::string submit;   // the form's submit action (empty: none)
        bool action = false;  // an action's argument
        const model::Item* item = nullptr;  // the form's section, or the action
        lv_obj_t* reset = nullptr;
        lv_obj_t* apply = nullptr;
        lv_obj_t* result = nullptr;
        bool busy = false;
    };
    // Values outside the page that conditions and bounds follow: one subscription at
    // their common ancestor (section 7.3).
    struct Watch {
        std::string path;
        JsonDocument values;
        bool has = false;
    };
    struct EventInfo {
        std::string path;
        model::Toast toast = model::Toast::None;
        std::string label;
    };
    // A control whose range is another value's (ui.bounds), and the one its
    // schema gives, which that value scales.
    struct Follow {
        size_t bound;
        double min, max;
        bool ranged;
    };
    struct RowRef;
    using SchemaHandler = std::function<void(tesser::Status, JsonVariantConst)>;
    struct Bound;
    struct Widgets;
    struct Fold {
        LvglUi* ui = nullptr;
        lv_obj_t* body = nullptr;
        std::function<void(lv_obj_t*)> build;  // until it is opened
        size_t draft = 0;                      // drafting_ and skip_ where it is
        const model::Item* skip = nullptr;
    };
    using Status = tesser::Status;

    void chrome();
    void loadRoot();
    // Shows the route's top (the menu when it is empty) from the next
    // timer pass: taps that navigate delete the control they come from.
    void requestShow();
    void show();
    void showMenu();
    void showNodeMenu();
    void showPage();
    void drawPage();
    // Views (section 8): a node's entries, read from its /_ui (again after a
    // refusal that may pass), then a view's page, a part at a time.
    void readViews(const std::string& node, int attempt, std::function<void(std::vector<model::MenuEntry>)> done);
    void rootRead();
    void showView(const std::string& node, const std::string& id);
    void nextPart();
    // The node something on the page belongs to, as a route has it.
    std::string rootOf(std::string_view path) const;
    void clearPage();
    void clearContent();
    void endHolds();
    void drawMenu(const std::vector<model::MenuEntry>& menu, const std::string& home, const std::string& root);
    void refreshMenu();
    void schema(const std::string& path, int depth, SchemaHandler done);
    void failed(const char* what, tesser::Status s, JsonVariantConst body);
    static size_t entries(const std::vector<model::MenuEntry>& menu);
    static std::string only(const std::vector<model::MenuEntry>& menu, const std::string& home);
    static bool same(const std::vector<model::MenuEntry>& a, const std::vector<model::MenuEntry>& b);
    void message(const char* text, bool retry);
    void setTitle(const std::string& title);
    // What the page subscribes to: one part, or a view's, one for each node
    // it shows. An element's page has its list, whole.
    struct Part {
        std::string path;
        std::string keys;  // empty: all
        int depth = 0;     // tesser::Query::kUnlimited
        bool subscribed = false;
        bool polled = false;   // no subscription to be had: read once a second
        bool retry = false;    // subscribed again in a while
        bool reading = false;  // a poll's read is in flight
    };
    void pageParts();
    static tesser::Query partQuery(const Part& part);
    void subscribe();
    void subscribe(size_t part);
    void pollLater(size_t part);
    void poll();  // every part
    void poll(size_t part);
    void unsubscribe();
    void onNotification(JsonObjectConst envelope);
    void apply(std::string_view path, JsonVariantConst body);
    void setValues(JsonVariantConst body, const std::string& at);
    static void applyTo(JsonDocument& doc, const std::string& at, std::string_view path, JsonVariantConst body);

    // Rendering
    lv_obj_t* card(const model::Item& section);
    void items(lv_obj_t* parent, const std::vector<model::Item>& list);
    void advanced(lv_obj_t* parent, const std::vector<model::Item>& list);
    void leaf(lv_obj_t* parent, const model::Item& item);
    void link(lv_obj_t* parent, const model::Item& item, const Route& target);
    void dot(lv_obj_t* parent, bool online);
    void action(lv_obj_t* parent, const model::Item& item);
    void form(lv_obj_t* parent, const model::Item& section);
    void params(lv_obj_t* parent, const model::Item& action);
    void list(lv_obj_t* parent, const model::Item& item);
    void log(lv_obj_t* parent, const model::Item& item);
    void rows(Bound& b, JsonVariantConst value);
    void removeFooter();
    bool lastOnly() const;
    void webOnly(lv_obj_t* parent, const std::string& text);
    void numberUnit(Bound& b, double v);
    void showSummary(Bound& b);
    void eye(Bound& b, lv_obj_t* parent);
    void clearSecret(Bound& b);
    void control(Bound& b, lv_obj_t* parent, model::Widget w);
    static model::Widget inputOf(const Bound& b);
    Bound& bind(const model::Item& item, lv_obj_t* row);
    lv_obj_t* row(lv_obj_t* parent, bool column);
    lv_obj_t* label(lv_obj_t* parent, const std::string& text, bool grow);
    lv_obj_t* icon(lv_obj_t* parent, std::string_view name);
    // A tap on `label` tells what `item` has as a description; null: the page.
    void helps(lv_obj_t* label, const model::Item* item);
    void describe(const std::string& path);
    void drawTitle();
    lv_obj_t* named(lv_obj_t* parent, const model::Item& item, bool grow, bool column = false);
    lv_obj_t* button(lv_obj_t* parent, const std::string& text, std::string_view style = {}, std::string_view icon = {});
    void focusable(lv_obj_t* obj) { focus_.add(obj); }
    std::string fit(std::string_view text) const { return lcd::fit(text, font_); }
    void setLabel(lv_obj_t* label, const char* text);
    void setLabel(lv_obj_t* label, const std::string& text) { setLabel(label, text.c_str()); }
    static void onSliderKey(lv_event_t* e);
    // `build` fills its body, the first time it is opened.
    lv_obj_t* collapsible(lv_obj_t* parent, const std::string& title, std::function<void(lv_obj_t*)> build,
                          std::string_view icon = {});
    void toggle(Fold& fold, lv_obj_t* head);
    // The controls bound since `first` get their values, choices, conditions.
    void filled(size_t first);
    void section(lv_obj_t* body, const model::Item& card);
    // Room for one more row; if not, `parent` gets a note, once.
    bool roomFor(lv_obj_t* parent);

    // Values
    JsonVariantConst valueAt(std::string_view path) const;
    void setValueAt(std::string_view path, JsonVariantConst value);
    void syncAll();
    void sync(Bound& b);
    void conditions(Bound& b);
    bool holds(const std::vector<model::Condition>& conds) const;
    // Whether the page's own subscription brings `path`; what it doesn't is
    // watched (watchOutside()). The value of either: unbound until read.
    bool onPage(std::string_view path) const;
    JsonVariantConst followed(std::string_view path) const;
    void followBounds();

    // Writes and calls
    void write(Bound& b, const std::string& json);
    // A value from a control: written, or kept in its draft.
    void commit(Bound& b, const std::string& json);
    // The control shows the device's value again: its edit isn't sent.
    void restore(Bound& b);
    // Value charts move on with time, whether their value changes or not.
    void chartsMove(uint32_t now);
    void draftChanged(size_t draft);
    void submitDraft(size_t draft);
    void resetDraft(size_t draft);
    // A write nothing on screen waits for (a list's row switch, a list
    // replaced); the reply's value goes into the page's values.
    void send(const std::string& path, const std::string& json, const std::string& what,
              std::function<void()> done = nullptr);
    void addElement(Bound& list, const std::string& key);
    void removeElement();
    void moveFooter();
    size_t placeOf(JsonArrayConst list) const;
    void showPlace();
    void moveElement(bool down);
    void showSuggestions();
    void drawSuggestions(JsonArrayConst found);
    void drawFresh();
    void saveFresh();
    JsonVariantConst elementOf(JsonVariantConst list) const;
    // On OK, `yes`; otherwise `no`; neither when the page is left.
    void ask(const std::string& question, std::function<void()> yes, std::function<void()> no = nullptr) {
        question_.ask(question, font_, std::move(yes), std::move(no));
    }
    void ensureEvents();
    void ensureAuth();
    void openSignIn();
    void accountTapped();
    void updateHeader();
    bool narrow() const;  // no room for more than a button beside the title
    void openActions();
    void showActions(size_t next = 0);
    void signedIn(const model::Item& action, JsonVariantConst reply);
    bool allowed(const model::Item& item) const;
    void watchOutside();
    std::vector<std::string> outside(const model::Item& item) const;
    void watchNode();
    void readStub();
    void setOffline(bool offline);
    void loadChoices(Bound& b);
    void keepAlive(uint32_t now);
    bool offlineRefused(const std::string& what, std::string_view path);
    // Whether the node `path` belongs to is known to be offline.
    bool offlineAt(std::string_view path) const;
    void watchNodes();
    void readStubs();
    void nodeState(const std::string& root, bool online);
    void dimAway(size_t first);
    void eventNotified(const std::string& path, JsonVariantConst body);
    std::string nodeRoot() const;
    void call(Bound& b, const std::string& arg);
    void confirmThen(Bound& b, const std::string& arg);
    void textDone(Bound& b, bool ok);
    static std::string controlJson(const Bound& b);
    void moved(Bound& b, lv_event_code_t code);
    void typed(Bound& b, lv_event_code_t code, bool numeric);
    void toast(const std::string& text, model::Toast kind = model::Toast::Error) { toasts_.show(text, kind); }
    void error(const std::string& what, Status s, JsonVariantConst body);
    void connection(bool ok);

    // Keyboard
    void keyboard(Bound& b, lv_obj_t* textarea, bool numeric);
    void hideKeyboard();

    static void onEvent(lv_event_t* e);
    static void onRow(lv_event_t* e);
    void rowEvent(RowRef& r, lv_event_t* e);
    static void onShow(void* user);
    static void onChrome(lv_event_t* e);
    void event(Bound& b, lv_event_t* e);

    tesser::ApiClient& client_;
    lv_display_t* display_;
    const lv_font_t* font_ = nullptr;
    // Sizes, smaller on small screens (a 135-pixel side).
    struct Metrics {
        bool compact = false;
        int32_t header = 36, row = 32, entry = 40, listRow = 36, pad = 6, cardPad = 8, button = 32, fieldPad = 6,
                chart = 70, segmented = 38;
    } m_;
    std::shared_ptr<int> alive_;

    // Parts with their own state (lvgl_parts.h). The focus outlives those
    // that use it.
    lcd::Focus focus_;
    lcd::Toasts toasts_;
    lcd::Question question_;
    lcd::Keyboard keyboard_;
    lcd::NodeAccess access_;  // to each node

    // Chrome
    lv_obj_t* screen_ = nullptr;
    lv_obj_t* header_ = nullptr;
    lv_obj_t* backButton_ = nullptr;
    lv_obj_t* title_ = nullptr;
    lv_obj_t* dot_ = nullptr;
    lv_obj_t* content_ = nullptr;
    lv_obj_t* retry_ = nullptr;
    bool showPending_ = false;
    Bound* typing_ = nullptr;  // the field the keyboard edits
    lv_timer_t* retryTimer_ = nullptr;
    lv_timer_t* pollTimer_ = nullptr;

    // The node
    std::string root_ = "/";
    std::string rootLabel_;
    bool rootLoaded_ = false;
    std::vector<model::MenuEntry> menu_;
    std::vector<model::MenuEntry> views_;  // of those, its views
    bool menuShown_ = false;  // the menu is the start screen (more than one entry)
    std::vector<Route> route_;
    std::string empty_;

    // The open page (section 10.2: one at a time)
    uint32_t gen_ = 0;  // bumped on every page change: late replies are dropped
    bool loading_ = false;
    model::Page page_;
    JsonDocument values_;
    bool hasValues_ = false;
    std::string subscribed_;  // the menu's subscription, if any
    std::vector<Part> parts_;  // the page's
    std::unique_ptr<model::View> view_;  // the page is a view
    size_t viewAt_ = 0;                  // its part being read
    std::vector<std::string> remotes_;   // the remote nodes a view may show
    lv_timer_t* viewTimer_ = nullptr;    // reads /_ui again
    std::function<void()> viewRetry_;
    bool watching_ = false;   // the subscription is the menu's, for nodes coming and going
    bool refreshing_ = false;
    lv_timer_t* menuTimer_ = nullptr;
    std::vector<std::unique_ptr<Bound>> bound_;
    std::vector<Follow> follows_;
    std::vector<std::unique_ptr<Fold>> folds_;
    bool cut_ = false;  // the page stopped for lack of memory, and says so
    std::vector<Draft> drafts_;
    size_t drafting_ = 0;                  // while drawing a draft's controls: its index + 1
    const model::Item* skip_ = nullptr;    // while drawing a form: its submit action, drawn last
    JsonDocument listValue_;               // an element page's list
    JsonDocument elementSchema_;           // and its element's schema
    bool listEditable_ = false;
    // An element's page of a list with ui.reorder: its place, moved.
    bool listOrdered_ = false;
    bool moving_ = false;
    lv_obj_t* moveUp_ = nullptr;
    lv_obj_t* moveDown_ = nullptr;
    lv_obj_t* place_ = nullptr;
    lv_obj_t* remove_ = nullptr;     // Remove, where only the last element can go (lastOnly())
    lv_obj_t* removeWhy_ = nullptr;  // and the line that says so
    SignInHandler onSignIn_;
    SignOutHandler onSignOut_;
    lv_obj_t* signIn_ = nullptr;      // the header's sign-in button
    lv_obj_t* nodeButton_ = nullptr;  // and the node's menu
    Watch watch_;                     // conditions' values outside the page
    std::string stubPath_;            // a remote node's stub, watched for its online state
    bool offline_ = false;
    std::vector<std::string> shown_;    // the remote nodes the open view shows
    std::vector<std::string> away_;     // of those, the ones offline
    std::vector<std::string> missing_;  // and those it was drawn without
    lv_timer_t* stubTimer_ = nullptr;
    bool redraw_ = false;    // one is back: drawn again when nothing is in hand
    int32_t scrollTo_ = 0;   // where the page was
    // Events (section 7.8): one subscription per node, for toasts.
    std::string eventsPath_;
    std::vector<EventInfo> eventInfo_;
    std::vector<std::unique_ptr<lcd::LogBox>> logs_;  // the page's log widgets
    bool online_ = true;

    // Styles shared by every row and label rather than set on each
    // object: LVGL allocates an object's local styles one by one, and a
    // 62-row list took half the free heap of an ESP32 without PSRAM.
    void initStyles();
    bool styled_ = false;
    lv_style_t rowStyle_, columnStyle_, listRowStyle_, summaryStyle_, growStyle_;
    lv_style_t neutralStyle_, dangerStyle_, quietStyle_, warningStyle_, helpStyle_;
};

}  // namespace tesserui

#endif
