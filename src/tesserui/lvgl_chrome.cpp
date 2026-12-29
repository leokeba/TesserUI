// What surrounds a page: the header, messages, the keyboard under its field,
// what a back button does, styles.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

void LvglUi::chrome() {
    if (!font_) font_ = LV_FONT_DEFAULT;
    int32_t shortSide = lv_display_get_horizontal_resolution(display_);
    if (lv_display_get_vertical_resolution(display_) < shortSide) shortSide = lv_display_get_vertical_resolution(display_);
    if (shortSide < 200) {
        // A 135x240 screen: everything tighter.
        m_.compact = true;
        m_.header = 24;
        m_.row = 24;
        m_.entry = 28;
        m_.listRow = 26;
        m_.pad = 3;
        m_.cardPad = 4;
        m_.button = 24;
        m_.fieldPad = 2;
        m_.chart = 40;
        m_.segmented = 28;
    }
    initStyles();
    lv_theme_t* theme = lv_theme_default_init(display_, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_ORANGE),
                                              true, font_);
    lv_display_set_theme(display_, theme);
    screen_ = lv_display_get_screen_active(display_);
    lv_obj_clean(screen_);
    lv_obj_set_style_text_font(screen_, font_, 0);
    lv_obj_set_flex_flow(screen_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(screen_, 0, 0);
    lv_obj_set_style_pad_row(screen_, 0, 0);
    lv_obj_set_scrollable(screen_, false);

    header_ = lv_obj_create(screen_);
    lv_obj_set_size(header_, LV_PCT(100), m_.header);
    lv_obj_set_flex_flow(header_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(header_, 4, 0);
    lv_obj_set_style_pad_ver(header_, 0, 0);
    lv_obj_set_style_pad_column(header_, m_.compact ? 3 : 6, 0);
    lv_obj_set_style_radius(header_, 0, 0);
    lv_obj_set_style_border_width(header_, 0, 0);
    lv_obj_set_scrollable(header_, false);

    backButton_ = lv_button_create(header_);
    lv_obj_set_size(backButton_, m_.compact ? 26 : 40, m_.header - 8);
    lv_obj_t* arrow = lv_label_create(backButton_);
    setLabel(arrow, LV_SYMBOL_LEFT);
    lv_obj_center(arrow);
    lv_obj_add_event_cb(backButton_, onChrome, LV_EVENT_CLICKED, this);
    lv_obj_set_hidden(backButton_, true);

    title_ = lv_label_create(header_);
    lv_obj_set_flex_grow(title_, 1);
    lv_obj_add_event_cb(title_, onChrome, LV_EVENT_CLICKED, this);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_MODE_DOTS);
#if LV_FONT_MONTSERRAT_16
    if (!m_.compact) lv_obj_set_style_text_font(title_, &lv_font_montserrat_16, 0);
#endif
    setLabel(title_, "");
    // One line, ending in dots: with no room for a word, it would wrap by
    // the letter.
    lv_obj_set_height(title_, lv_font_get_line_height(lv_obj_get_style_text_font(title_, LV_PART_MAIN)));

    signIn_ = lv_button_create(header_);
    lv_obj_set_height(signIn_, m_.header - 8);
    lv_obj_set_style_pad_hor(signIn_, m_.compact ? 4 : 8, 0);
    lv_obj_set_style_pad_ver(signIn_, 0, 0);
    lv_obj_t* si = lv_label_create(signIn_);
    lv_obj_center(si);
    lv_obj_add_event_cb(signIn_, onChrome, LV_EVENT_CLICKED, this);
    lv_obj_set_hidden(signIn_, true);

    nodeButton_ = lv_button_create(header_);
    lv_obj_set_size(nodeButton_, m_.compact ? 24 : 36, m_.header - 8);
    lv_obj_t* bars = lv_label_create(nodeButton_);
    setLabel(bars, LV_SYMBOL_BARS);
    lv_obj_center(bars);
    lv_obj_add_event_cb(nodeButton_, onChrome, LV_EVENT_CLICKED, this);
    lv_obj_set_hidden(nodeButton_, true);

    dot_ = lv_obj_create(header_);
    lv_obj_set_size(dot_, 10, 10);
    lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(dot_, 0, 0);
    lv_obj_set_style_margin_right(dot_, m_.compact ? 0 : 4, 0);
    connection(true);

    content_ = lv_obj_create(screen_);
    lv_obj_set_width(content_, LV_PCT(100));
    lv_obj_set_flex_grow(content_, 1);
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(content_, m_.pad, 0);
    lv_obj_set_style_pad_row(content_, m_.pad, 0);
    lv_obj_set_style_radius(content_, 0, 0);
    lv_obj_set_style_border_width(content_, 0, 0);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);

    keyboard_.create(screen_);
    toasts_.create(lv_display_get_layer_top(display_), font_);
}

void LvglUi::setLabel(lv_obj_t* label, const char* text) {
    std::string t = fit(text ? text : "");
    lv_label_set_text(label, t.c_str());
}

void LvglUi::initStyles() {
    if (styled_) return;
    styled_ = true;
    for (lv_style_t* st : {&rowStyle_, &columnStyle_}) {
        lv_style_init(st);
        lv_style_set_width(st, LV_PCT(100));
        lv_style_set_height(st, LV_SIZE_CONTENT);
        lv_style_set_layout(st, LV_LAYOUT_FLEX);
        lv_style_set_flex_flow(st, st == &columnStyle_ ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
        lv_style_set_flex_main_place(st, LV_FLEX_ALIGN_START);
        lv_style_set_flex_cross_place(st, LV_FLEX_ALIGN_CENTER);
        lv_style_set_flex_track_place(st, LV_FLEX_ALIGN_CENTER);
        lv_style_set_pad_row(st, 4);
        lv_style_set_pad_column(st, 6);
    }
    lv_style_set_min_height(&rowStyle_, m_.row);
    // A list's element: a line under it.
    lv_style_init(&listRowStyle_);
    lv_style_set_min_height(&listRowStyle_, m_.listRow);
    lv_style_set_border_side(&listRowStyle_, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(&listRowStyle_, 1);
    lv_style_set_border_color(&listRowStyle_, lv_palette_main(LV_PALETTE_GREY));
    lv_style_set_border_opa(&listRowStyle_, LV_OPA_30);
    // Its values after its name: dimmer, giving way to the name.
    lv_style_init(&summaryStyle_);
    lv_style_set_text_opa(&summaryStyle_, LV_OPA_70);
    lv_style_set_max_width(&summaryStyle_, LV_PCT(55));
    lv_style_init(&growStyle_);
    lv_style_set_flex_grow(&growStyle_, 1);
    // Buttons (ui.style); a primary one is the theme's.
    lv_style_init(&neutralStyle_);
    lv_style_set_bg_color(&neutralStyle_, lv_color_hex(0x454b54));
    lv_style_init(&dangerStyle_);
    lv_style_set_bg_color(&dangerStyle_, lv_palette_main(LV_PALETTE_RED));
    lv_style_init(&quietStyle_);
    lv_style_set_bg_opa(&quietStyle_, LV_OPA_TRANSP);
    lv_style_set_shadow_width(&quietStyle_, 0);
    // A label with a description to read.
    lv_style_init(&helpStyle_);
    lv_style_set_text_decor(&helpStyle_, LV_TEXT_DECOR_UNDERLINE);
    // A read-only value to notice (ui.style "warning").
    lv_style_init(&warningStyle_);
    lv_style_set_bg_color(&warningStyle_, lv_palette_main(LV_PALETTE_AMBER));
    lv_style_set_bg_opa(&warningStyle_, LV_OPA_20);
    lv_style_set_border_color(&warningStyle_, lv_palette_main(LV_PALETTE_AMBER));
    lv_style_set_border_width(&warningStyle_, 1);
    lv_style_set_radius(&warningStyle_, 6);
    lv_style_set_pad_hor(&warningStyle_, m_.compact ? 4 : 8);
    lv_style_set_pad_ver(&warningStyle_, m_.compact ? 2 : 4);
}

void LvglUi::escape() {
    if (question_.open()) {
        question_.answer(false);
    } else if (keyboard_.isOpen()) {
        keyboard_.cancel();
        hideKeyboard();
    } else if (focus_.editing()) {
        focus_.stopEditing();
        // A slider moved but not asked about yet (ui.confirm): back.
        for (auto& b : bound_) {
            if (b->unsent) restore(*b);
        }
    } else {
        back();
    }
}

void LvglUi::onChrome(lv_event_t* e) {
    LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
    lv_obj_t* target = lv_event_get_target_obj(e);
    if (target == ui->backButton_) {
        ui->back();
    } else if (target == ui->retry_) {
        ui->requestShow();
    } else if (target == ui->signIn_) {
        ui->accountTapped();
    } else if (target == ui->title_) {
        ui->describe(ui->page_.path);
    } else if (target == ui->nodeButton_) {
        ui->openActions();
    }
}

void LvglUi::setTitle(const std::string& title) {
    setLabel(title_, title.c_str());
    bool canGoBack = !route_.empty() && (menuShown_ || route_.size() > 1);
    focus_.header(backButton_, canGoBack);
    lv_obj_set_hidden(backButton_, !canGoBack);
}

// The title, once its page is built: tapped, it tells what the page is.
void LvglUi::drawTitle() {
    lv_obj_remove_style(title_, &helpStyle_, 0);
    if (page_.described) lv_obj_add_style(title_, &helpStyle_, 0);
    lv_obj_set_clickable(title_, page_.described);
}

void LvglUi::message(const char* textToShow, bool retry) {
    lv_obj_t* l = lv_label_create(content_);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, 40, 0);
    setLabel(l, textToShow);
    retry_ = nullptr;
    if (retry) {
        retry_ = lv_button_create(content_);
        lv_obj_align(retry_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_t* t = lv_label_create(retry_);
        setLabel(t, "Retry");
        lv_obj_add_event_cb(retry_, onChrome, LV_EVENT_CLICKED, this);
        focusable(retry_);
        focus_.first();
    }
}

void LvglUi::error(const std::string& what, Status s, JsonVariantConst body) {
    if (s == Status::Timeout) connection(false);
    const char* msg = body["message"];
    std::string t = what.empty() ? std::string() : what + ": ";
    t += msg ? msg : tesser::toString(s);
    const lcd::NodeAccess::Node* a = access_.find(nodeRoot());
    if (s == Status::Unauthorized && a && !a->login.empty()) t += " (sign in)";
    toast(t);
}

void LvglUi::connection(bool ok) {
    online_ = ok;
    lv_obj_set_style_bg_color(dot_, ok ? lv_palette_main(LV_PALETTE_GREEN) : lv_palette_main(LV_PALETTE_RED), 0);
}

void LvglUi::keyboard(Bound& b, lv_obj_t* textarea, bool numeric) {
    typing_ = &b;
    keyboard_.open(textarea, numeric);
    // Room for the field above the keyboard.
    int32_t h = lv_display_get_vertical_resolution(display_);
    lv_obj_set_style_pad_bottom(content_, h / 2, 0);
    lv_obj_update_layout(content_);
    lv_obj_scroll_to_view_recursive(textarea, LV_ANIM_OFF);
}

void LvglUi::hideKeyboard() {
    typing_ = nullptr;
    keyboard_.close();
    if (content_) lv_obj_set_style_pad_bottom(content_, m_.pad, 0);
}

}  // namespace tesserui

#endif
