// Parts of the LVGL renderer with a state of their own, which LvglUi holds:
// what an encoder focuses, messages, questions, the keyboard, a log's lines,
// and who this client is to each node. None knows the page or LvglUi. Not
// for applications.
#pragma once

#if __has_include(<lvgl.h>)

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <ArduinoJson.h>
#include <lvgl.h>

#include "tesser/client.h"
#include "tesserui/model.h"

namespace tesserui {
namespace lcd {

// Text in `font`: characters it has no glyph for become their ASCII
// look-alikes (a minus sign, dashes, curly quotes, accented letters), so a
// device's "Jog −" doesn't show a box. A font that has them keeps them.
std::string fit(std::string_view text, const lv_font_t* font);

// What an encoder or a keypad moves between: the page's controls, or those
// of what is open over it. On a touchscreen alone nothing goes in the group,
// whose focus would show a cursor in a field.
class Focus {
public:
    Focus();
    ~Focus();
    Focus(const Focus&) = delete;
    Focus& operator=(const Focus&) = delete;

    // The page's group, for the application to attach: used from then on.
    lv_group_t* group() {
        used_ = true;
        return group_;
    }
    // An input the UI itself moves between the groups.
    void input(lv_indev_t* indev);

    // A control of the page, brought into view when focused.
    void add(lv_obj_t* obj);
    // One of the header's buttons, which outlive the page, while it is shown.
    void header(lv_obj_t* obj, bool shown);
    // The page's first control takes the focus, rather than the back button.
    void first();
    // The page's controls are gone.
    void clear();

    // A question's or the keyboard's controls, alone in the input's group
    // until endModal(): the page behind can't take the focus.
    void modal(lv_obj_t* const* objs, size_t n, bool editing);
    void endModal();

    // Whether turning the encoder changes the focused control rather than
    // moving on; and whether that control is `obj`.
    bool editing() const { return used_ && lv_group_get_editing(group_); }
    bool editing(const lv_obj_t* obj) const { return editing() && lv_group_get_focused(group_) == obj; }
    void stopEditing();

private:
    void outline(lv_obj_t* obj);

    lv_group_t* group_;
    lv_group_t* modal_ = nullptr;
    lv_indev_t* indev_ = nullptr;
    bool used_ = false;
    lv_obj_t* first_ = nullptr;
    lv_style_t outline_;
};

// A message at the bottom of the screen for three seconds, one at a time.
class Toasts {
public:
    Toasts() = default;
    ~Toasts();
    Toasts(const Toasts&) = delete;
    Toasts& operator=(const Toasts&) = delete;

    void create(lv_obj_t* layer, const lv_font_t* font);
    void show(const std::string& text, model::Toast kind);
    // Hides `text`, unless another was shown since.
    void hide(const char* text);
    void tick(uint32_t now);

private:
    void hide();

    lv_obj_t* box_ = nullptr;
    lv_obj_t* label_ = nullptr;
    const lv_font_t* font_ = nullptr;
    uint32_t until_ = 0;
};

// A question (ui.confirm) with Cancel and OK, or a text to read, one at a time.
class Question {
public:
    explicit Question(Focus& focus) : focus_(focus) {}
    ~Question();
    Question(const Question&) = delete;
    Question& operator=(const Question&) = delete;

    // `no`, if it matters, runs on Cancel. Ignored while one is open.
    void ask(const std::string& text, const lv_font_t* font, std::function<void()> yes, std::function<void()> no);
    // Something to read, with a Close button.
    void tell(const std::string& text, const lv_font_t* font);
    bool open() const { return box_ != nullptr; }
    void answer(bool ok);
    // Closed without an answer: what it was about is gone.
    void drop();

private:
    static void onAnswer(lv_event_t* e);
    void show(const std::string& text, const lv_font_t* font, const char* no, const char* yes);

    Focus& focus_;
    lv_obj_t* box_ = nullptr;
    lv_obj_t* ok_ = nullptr;
    std::function<void()> yes_, no_;
};

// The keyboard over the lower half of the screen, for one field at a time.
// Its keys send the field LV_EVENT_READY or LV_EVENT_CANCEL.
class Keyboard {
public:
    explicit Keyboard(Focus& focus) : focus_(focus) {}
    Keyboard(const Keyboard&) = delete;
    Keyboard& operator=(const Keyboard&) = delete;

    void create(lv_obj_t* screen);  // which owns it
    void open(lv_obj_t* textarea, bool numeric);
    bool isOpen() const { return field_ != nullptr; }
    // As its cancel key.
    void cancel();
    void close();

private:
    Focus& focus_;
    lv_obj_t* keys_ = nullptr;
    lv_obj_t* field_ = nullptr;
};

// A log widget's lines (ui.widget "log") in `box`: `lines` of them at most,
// and a byte budget, on a board with little heap to spare.
class LogBox {
public:
    LogBox(const model::Item& item, lv_obj_t* box, const lv_font_t* font);

    const std::string& path() const { return path_; }
    bool toasts() const { return toasts_; }  // its events are also toasted
    void append(const std::string& text);
    void clear();

private:
    void draw();

    std::string path_;
    bool toasts_;
    size_t most_;
    lv_obj_t* box_;
    const lv_font_t* font_;
    std::vector<std::string> lines_;
    size_t bytes_ = 0;
};

// Who this client is to each node (section 7.4): the actions a node's schema
// marks as its login and whoami, and the level whoami answers. The same read
// finds the node-wide actions (section 6.7).
class NodeAccess {
public:
    struct Node {
        std::string root;
        bool asked = false;
        std::string login;   // the login action's path
        std::string whoami;  // the whoami action's path
        model::Access level = model::Access::None;  // unknown: nothing disabled
        std::string device;  // a remote node's id, for the token
        struct Action {
            std::string path;
            model::Access above;  // what its ancestors require
        };
        std::vector<Action> actions;  // those with ui.placement "node"
    };

    explicit NodeAccess(tesser::ApiClient& client) : client_(client), alive_(std::make_shared<int>(0)) {}
    NodeAccess(const NodeAccess&) = delete;
    NodeAccess& operator=(const NodeAccess&) = delete;

    // Called when a node's actions or level are learned.
    void onChange(std::function<void()> handler) { changed_ = std::move(handler); }
    // Reads the node's schema, then its level, the first time.
    void ask(const std::string& root);
    void askLevel(const std::string& root);
    // Null: not asked about. Valid until the next ask().
    Node* find(std::string_view root);
    const Node* find(std::string_view root) const { return const_cast<NodeAccess*>(this)->find(root); }
    // Whether the node lets this client use what requires `access`. True
    // while the level is unknown: the node's refusals still apply.
    bool allows(std::string_view root, model::Access access) const;

private:
    void discover(const std::string& root, int depth);

    tesser::ApiClient& client_;
    std::function<void()> changed_;
    std::vector<Node> nodes_;
    std::shared_ptr<int> alive_;
};

}  // namespace lcd
}  // namespace tesserui

#endif
