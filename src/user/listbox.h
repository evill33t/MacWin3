// List box state, shared with combobox.cpp.
#pragma once
#include "user/controls.h"

namespace user {

// The text comparison used for sorting and searching: like lstrcmpi, punctuation before digits before
// letters. Pure functions, unit tested.
int listCompare(std::string_view a, std::string_view b);
bool listPrefixMatch(std::string_view item, std::string_view key);

struct LbItem {
    std::string text;
    u32 data = 0;
    bool sel = false;
    int height = 0;              // LBS_OWNERDRAWVARIABLE only
};

class ListBox : public Ctl {
public:
    static constexpr Kind kKind = Kind::ListBox;
    explicit ListBox(HWND16 hw) : Ctl(kKind, hw) {}
    u32 proc(u16 msg, u16 wp, u32 lp);

    HWND16 combo = 0;            // the combo box this list belongs to
    bool popup = false;          // dropped list of a combo box

    int count() const { return int(items_.size()); }
    int cur() const { return cur_; }
    int itemHeight() const { return itemH_; }
    const LbItem* item(int i) const { return i >= 0 && i < count() ? &items_[size_t(i)] : nullptr; }
    int heightOf(int i) const;
    int totalHeight(int maxItems) const;
    void setItemHeight(int px) { itemH_ = std::max(1, px); }
    bool hasStrings() const { return !ownerDraw() || (style() & LBS_HASSTRINGS); }
    bool ownerDraw() const { return style() & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE); }
    void select(int i, bool scroll);     // single selection, no notification
    void ensureVisible(int i);
    int findString(int after, std::string_view key, bool exact);
    void hover(Point client);            // dropped list: pointer tracking
    int itemAt(Point client) const;      // -1 when not on an item
    void measureFixed();
    void beginPopupTracking() { pressedInside_ = false; }

private:
    std::vector<LbItem> items_;
    int cur_ = -1;                       // selection of a single-selection list
    int caret_ = 0, anchor_ = 0, top_ = 0;
    int itemH_ = 16, colW_ = 0, extent_ = 0, xoff_ = 0;
    std::vector<int> tabs_;              // pixels
    bool redraw_ = true, dirty_ = false, focused_ = false, sizing_ = false;
    bool ring_ = false;                  // has the focus; focused_ is off for a moment while the caret moves
    bool wantV_ = false, wantH_ = false;
    bool capture_ = false, dragSelect_ = true, pressedInside_ = false;
    int dragFrom_ = -1;
    bool dragTurnsOn_ = true;
    int selAtDown_ = -1;
    u16 timer_ = 0;
    std::string typed_;
    u32 typedAt_ = 0;

    bool multi() const { return style() & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL); }
    bool extended() const { return style() & LBS_EXTENDEDSEL; }
    bool variable() const { return style() & LBS_OWNERDRAWVARIABLE; }
    bool columns() const { return style() & LBS_MULTICOLUMN; }
    bool sorted() const { return style() & LBS_SORT; }
    bool active() const { return focused_ || popup; }
    int perColumn() const;
    int columnWidth() const;
    int visibleCount() const;            // items that fit completely from top_ on
    int maxTop() const;
    Rect itemRect(int i) const;
    bool isSelected(int i) const { const LbItem* it = item(i); return it && (multi() ? it->sel : i == cur_); }

    HWND16 owner() const;                // receiver of the owner-draw messages
    void ownerIds(u16& type, u16& id, HWND16& hwnd) const;
    u16 measureItem(int index, u32 data, int def);
    int compareItems(const LbItem& a, int ia, const LbItem& b, int ib);
    void deleteNotify(int i);
    void notify(u16 code);

    int add(FarPtr p, u32 data);
    int insertAt(int index, LbItem it);
    int sortedPlace(const LbItem& it);
    int remove(int i);
    void reset();

    void setTop(int t);
    void updateScroll();
    void changed();                      // contents changed: scroll bars + repaint
    void fitHeight();
    void redrawItem(int i, u16 action = ODA_DRAWENTIRE);
    void paint(HDC16 dc, const Rect& area);
    void drawOne(HDC16 dc, int i, u16 action, HGDIOBJ16 brush, u32 textColor);
    void askOwner(HDC16 dc, int i, u16 action, const Rect& r);
    Region opening() const;              // where items may be drawn, client coordinates
    void drawText(HDC16 dc, const std::string& s, int x, int y, const Rect& clip);
    void moveCaret(int i, bool scroll);
    void selectRange(int a, int b, bool on);
    void onScroll(bool vertical, u16 code, int pos);
    void onKey(u16 vk);
    void onChar(u8 ch);
    void onButtonDown(Point p, u16 keys, bool dbl);
    void onDrag(Point p);
    void onButtonUp(Point p);
    u32 setSel(u16 on, int index);
};

// Creates the list of a combo box (ComboLBox class).
HWND16 createComboList(HWND16 combo, u32 lbStyle, bool dropped, u16 id, const Rect& rc);
}  // namespace user
