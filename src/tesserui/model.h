// Schema -> UI model for the LVGL renderer (docs/DESIGN.md sections 4 to 6):
// widget inference, hints, layout and the menu. The web renderer's model
// (web/src/model) is the reference; the two share no code, only the golden
// models in fixtures/ (section 11), which the host tests compare this one
// against. Platform-independent: no LVGL here.
//
// A page is built from the schema JSON of its object and holds what the
// renderer needs once that JSON is freed (section 10.2).
#pragma once

#include <stdint.h>
#include <string.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <ArduinoJson.h>

namespace tesserui {
namespace model {

// The semantic widgets of section 4 and section 5.1. Element: a custom
// element (section 9.8), whose name is Item::element.
enum class Widget : uint8_t {
    Readout,
    Toggle,
    Checkbox,
    Led,
    Slider,
    Knob,
    Number,
    Stepper,
    Bar,
    Gauge,
    Chart,
    Segmented,
    Select,
    Radio,
    Text,
    Password,
    Textarea,
    Color,
    Flags,
    Timezone,
    Button,
    Hold,
    Json,
    Events,
    Log,
    Table,
    List,
    File,
    Link,
    Element,
};

const char* toString(Widget w);

// A schema node's type, or an action's argument type (Any: raw JSON).
enum class NodeType : uint8_t {
    Unknown,
    Object,
    Boolean,
    Integer,
    Number,
    String,
    Action,
    Event,
    Custom,
    List,
    Array,
    File,
    Remote,
    Any,
};

const char* toString(NodeType t);
NodeType parseNodeType(std::string_view s);

struct Option {
    std::string value;
    std::string label;
};

// visibleWhen / enabledWhen (section 5.3): one test, all of which must hold.
struct Condition {
    std::string path;  // absolute
    bool equal = true;
    std::string literal;
};

std::vector<Condition> parseConditions(std::string_view text, std::string_view base, std::string_view root);
// `path` resolved against `base` (relative) or `root` (absolute).
std::string resolvePath(std::string_view path, std::string_view base, std::string_view root);
// Whether `value` (absent: null) passes the test: its JSON text equals the
// literal, or a string equals it unquoted. An absent value fails.
bool holds(const Condition& c, JsonVariantConst value);

// Text: a view's paragraph (section 8), its label.
enum class ItemKind : uint8_t { Leaf, Section, Link, Text };

// Access levels (TesserAPI section 13.1), ordered; None: not given.
enum class Access : uint8_t { None, Public, User, Admin };
const char* toString(Access a);
Access parseAccess(std::string_view s);
inline Access higher(Access a, Access b) { return b > a ? b : a; }

// ui.toast on an event (section 7.8): true, or the notification's kind.
enum class Toast : uint8_t { None, Info, Ok, Warn, Error };
const char* toString(Toast t);

// One leaf, section or link: what section 10.2 calls a widget descriptor.
// Fields that don't apply to its kind stay at their defaults.
// A string most items leave empty: 4 bytes then on a microcontroller, where a
// std::string takes 24. An Item has 20 of them,
// and a page up to a hundred Items.
class Str {
public:
    Str() = default;
    Str(const char* s) : Str(std::string_view(s ? s : "")) {}
    Str(const std::string& s) : Str(std::string_view(s)) {}
    explicit Str(std::string_view s) {
        if (s.empty()) return;
        text_.reset(new char[s.size() + 1]);
        memcpy(text_.get(), s.data(), s.size());
        text_[s.size()] = 0;
    }
    Str(const Str& o) : Str(o.view()) {}
    Str(Str&&) = default;
    Str& operator=(const Str& o) { return *this = Str(o.view()); }
    Str& operator=(Str&&) = default;

    bool empty() const { return !text_; }
    const char* c_str() const { return text_ ? text_.get() : ""; }
    size_t size() const { return view().size(); }
    std::string_view view() const { return c_str(); }
    operator std::string() const { return c_str(); }
    operator std::string_view() const { return view(); }
    void clear() { text_.reset(); }

    friend bool operator==(const Str& a, std::string_view b) { return a.view() == b; }
    friend bool operator!=(const Str& a, std::string_view b) { return a.view() != b; }
    friend std::string operator+(std::string a, const Str& b) { return a += b.c_str(); }
    friend std::string operator+(const Str& a, const char* b) { return std::string(a.c_str()) + b; }

private:
    std::unique_ptr<char[]> text_;
};

struct Item {
    ItemKind kind = ItemKind::Leaf;
    std::string name;
    std::string path;
    std::string label;
    Str icon;
    bool described = false;  // it has a description, read from the schema when asked for
    bool advanced = false;
    bool hidden = false;
    // The level changing it takes when above public: its own and its
    // ancestors' (TesserAPI section 13.1).
    Access access = Access::None;
    std::vector<Condition> visibleWhen;
    std::vector<Condition> enabledWhen;

    // Leaves
    Widget widget = Widget::Readout;
    NodeType schemaType = NodeType::Unknown;  // the node's own type
    NodeType type = NodeType::Unknown;        // the value's, or an action's argument's
    bool editable = false;
    bool hasMin = false, hasMax = false, hasStep = false;
    double min = 0, max = 0, step = 0;
    Str bounds;  // ui.bounds: the value whose magnitude or min/max these follow
    int8_t precision = -1;  // -1: none
    uint32_t maxLength = 0;
    Str unit;
    Str format;
    Str placeholder;
    Str confirm;
    Str style;
    Str returns;
    Str auth;  // actions: ui.auth, "login" or "whoami" (section 7.4)
    Str element;  // Widget::Element: its tag name
    Str value;    // the fixed argument a button sends (JSON text), if any
    std::vector<Option> options;
    bool hasOptions = false;  // `options` applies, even empty
    Str optionsFrom;  // ui.options: the keyed list whose keys are choices too
    Str optionsValue; // ...or the field of an object's children the choice writes
    std::vector<std::string> optionsLabel;  // ui.optionsLabel: the row fields a choice's label shows after its key
    Str optionsWhereField;          // ui.optionsWhere: a row is a choice if this field equals...
    Str optionsWherePath;           // ...the value at this path (resolved)
    bool secret = false;
    bool deferred = false;
    bool submit = false;
    Str suggests;  // actions: the sibling list they suggest elements for, which draws them
    bool hasField = false;  // typed actions: the argument's input
    Widget field = Widget::Readout;
    uint32_t keepalive = 0;
    std::vector<Item> params;  // an object argument's fields, paths relative to it
    Toast toast = Toast::None;  // events
    uint32_t history = 0;       // charts of a value: samples kept
    uint32_t lines = 0;         // logs: lines kept (ui.lines, 100 by default)
    std::vector<std::string> flagLabels;  // flags: one per bit (ui.labels)
    std::vector<Option> labels;  // numbers: some values' labels (ui.labels "-1=none,0=off")

    // Lists and arrays
    bool hasColumns = false;
    std::vector<Item> columns;  // the element's leaves, paths relative to it
    Str key;            // keyed lists: the field naming each element
    Str suggest;        // ui.suggest: the action whose reply's rows suggest elements
    Str suggestLabel;   // and its label
    bool elementForm = false;   // its elements are forms (ui.form on items): added through a draft
    uint32_t maxSize = 0;       // 0: none given
    bool fixed = false;         // arrays of a fixed length
    bool reorder = false;

    // Sections
    uint8_t level = 0;  // 1: card, 2: sub-section, 3 and more: collapsible group
    std::vector<Item> items;
    std::vector<Item> advancedItems;
    bool lazy = false;
    bool tabs = false;
    bool inlined = false;
    bool collapsed = false;
    bool form = false;

    // Links
    bool remote = false;
    bool online = true;
    Str summary;             // ui.summary: the value shown under its label, absolute
    std::vector<Item> summaryLeaf;   // and its leaf, to format it, when the schema reached it

    bool isAction() const { return schemaType == NodeType::Action; }
};

struct Page {
    std::string path;
    std::string label;
    bool described = false;
    std::vector<Item> cards;    // sections, level 1
    std::vector<Item> actions;  // buttons directly under the page
    // Subscription (section 7.3): `keys` when some children are left out.
    int depth = 0;  // -1: unlimited
    bool hasKeys = false;
    std::string keys;
};

struct MenuEntry {
    Access access = Access::None;  // the level its page's ancestors require
    std::string label;
    std::string icon;
    std::string path;  // empty: a ui.group heading
    bool remote = false;
    bool online = true;
    std::vector<MenuEntry> children;
};

// The page at `path` (section 6.1), from its object's schema. `root` is the
// path of the node it belongs to ("/", or a remote node's path). `menu`: the
// page's objects and remote nodes are menu entries, not cards (section 6.3).
// `above`: the level the page's ancestors require.
Page buildPage(JsonObjectConst schema, std::string_view path, std::string_view root = "/", bool menu = false,
               Access above = Access::None);
// The menu of the node at `home` (section 6.3), without view pages.
std::vector<MenuEntry> buildMenu(JsonObjectConst schema, std::string_view home = "/");
// What becomes a menu entry rather than a card: objects and remote nodes.
bool isEntry(JsonObjectConst schema);
// Whether the start page has values, lists or actions of its own.
bool hasOwnItems(JsonObjectConst schema);

// One leaf on its own (a list element's field, an array's element), with
// its node's root for conditions.
Item buildLeaf(std::string_view name, std::string_view path, JsonObjectConst schema, std::string_view parent,
               std::string_view root = "/", Access above = Access::None);

// ---- Views (section 8) -----------------------------------------------------

// A view page, flattened for a narrow screen: its rows stacked, its cards one
// after the other. Built part by part, each from its own schema read, so that
// no schema larger than a part's is held.
struct ViewPart {
    enum class Kind : uint8_t { Node, Text, Each, Link };
    Kind kind = Kind::Node;
    std::string path;   // the node, Link's page (no schema needed), or the object whose children Each repeats for
    std::string label;  // Text: the paragraph; else the label an Each gave
    std::string doc;    // the item (hints), or the one Each repeats, as JSON
    int card = -1;      // in View::cards; -1: none
};
struct View {
    struct Card {
        std::string label;
        bool single = false;  // one subtree: it is the card
        int at = -1;          // in the page's cards, once it has something
    };
    struct Watch {
        std::string path;
        int depth;
    };
    std::string label;
    std::string node;  // whose view it is: its paths are below it
    std::vector<ViewPart> parts;
    std::vector<Card> cards;
    std::vector<Watch> watched;  // what it shows, for viewSubs()
    int loose = -1;              // the page's card taking items outside cards
};
// The menu entries of a node's views: `ui` is its /_ui, `node` its path.
std::vector<MenuEntry> viewEntries(JsonObjectConst ui, std::string_view node);
// Splits "<node>/_ui/<id>"; false if it isn't a view's path.
bool viewPath(std::string_view path, std::string& node, std::string& id);
bool readView(JsonObjectConst ui, std::string_view node, std::string_view id, View& out);
// Replaces the Each at `i` by its item for each child in `schema`. Remote
// nodes among them are added to `remotes`.
void expandEach(View& view, size_t i, JsonObjectConst schema, std::vector<std::string>& remotes);
// Adds part `i` to the page, from its schema (null: it couldn't be read).
// `root`: the node it belongs to.
void addViewPart(Page& page, View& view, size_t i, JsonObjectConst schema, std::string_view root);
// One subscription per node involved, at the deepest path covering what the
// view shows of it, with the children it shows as keys.
struct ViewSub {
    std::string path;
    std::string keys;  // empty: all
    int depth = 0;     // -1: unlimited
};
std::vector<ViewSub> viewSubs(const View& view, const std::vector<std::string>& remotes);

// The schema below `root` at `path` (relative to it), crossing nothing.
JsonObjectConst schemaAt(JsonObjectConst root, std::string_view path);

std::string joinPath(std::string_view base, std::string_view name);
std::string parentPath(std::string_view path);
bool isUnder(std::string_view path, std::string_view base);

// ---- Formatting (section 4) ----------------------------------------------

// brightnessMax -> "Brightness max", pid_kp -> "Pid kp", HTTPPort -> "HTTP port".
std::string humanize(std::string_view name);
// Decimals in the shortest text of `step` (0.25 -> 2, 1e-7 -> 7).
int decimalsOf(double step);
// A value as text: the leaf's `format`, else its precision, else integers as
// they are and numbers with up to 3 decimals; bytes and seconds scaled, the
// unit after. Absent: an en dash.
std::string formatValue(JsonVariantConst v, const Item& leaf);
// A number's label (ui.labels "-1=none"), or null: shown instead of it.
const std::string* labelOf(double v, const Item& leaf);
// formatNumber(), or the value's label.
std::string formatShown(double v, const Item& leaf);
// The range `value`, read at ui.bounds, gives a control whose schema's range is
// `lo`..`hi` (`ranged`: it has one): a number scales that range to its
// magnitude, an object {min, max} or a two-element array is the range. False,
// and nothing changed, for anything else.
bool boundsFrom(JsonVariantConst value, bool ranged, double& lo, double& hi);
// An instant (ui.format "datetime"): local "YYYY-MM-DD HH:MM", or "—" for none.
std::string formatDatetime(JsonVariantConst v, const std::string& unit);
std::string formatNumber(double v, const Item& leaf);
// A keyed list row's choice label (ui.optionsLabel): the key, then the named
// fields as values are shown elsewhere, empty ones skipped, joined by " | ".
// `items` is the row's schema (its children give the units).
std::string choiceLabel(std::string_view key, JsonObjectConst row, const std::vector<std::string>& fields,
                        JsonObjectConst items);
// 1536 -> "1.5 KB", 2031616 -> "1.94 MB".
std::string formatBytes(int64_t n);
// 59 -> "59 s", 3725 -> "1 h 2 min", 90061 -> "1 d 1 h".
std::string formatDuration(int64_t n);
// The printf subset of ui.format: %d %i %u %f %e %g %s %%, with a precision.
std::string printfValue(std::string_view format, JsonVariantConst v);

}  // namespace model
}  // namespace tesserui
