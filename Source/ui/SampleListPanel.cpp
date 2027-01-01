#include "SampleListPanel.h"

// ================================================================================================
// Row
// ================================================================================================

class SampleListPanel::Row : public juce::Component
{
public:
    Row() { setMouseCursor (juce::MouseCursor::PointingHandCursor); }

    void paint (juce::Graphics& g) override
    {
        if (owner == nullptr || uiIndex < 0 || uiIndex >= owner->engine.getNumSlots())
            return;

        const auto& slot = owner->engine.slotAt (uiIndex);
        const juce::Colour col (slot.colourArgb);

        auto b = getLocalBounds().reduced (0, 2);

        if (dragging)
        {
            // row currently being dragged: outlined "lifted" look
            g.setColour (col.withAlpha (0.10f));
            g.fillRoundedRectangle (b.toFloat(), 6.0f);
            g.setColour (col.withAlpha (0.85f));
            g.drawRoundedRectangle (b.toFloat().reduced (0.5f), 6.0f, 1.2f);
        }
        else if (selected)
        {
            g.setColour (col.withAlpha (0.17f));
            g.fillRoundedRectangle (b.toFloat(), 6.0f);
            g.setColour (col);
            g.fillRoundedRectangle (juce::Rectangle<float> ((float) b.getX(), (float) b.getY() + 5.0f, 3.0f, (float) b.getHeight() - 10.0f), 1.5f);
        }
        else if (playing)
        {
            g.setColour (col.withAlpha (0.34f));
            g.fillRoundedRectangle (b.toFloat(), 6.0f);
        }
        else if (hover && ! anyDragging)
        {
            g.setColour (juce::Colours::white.withAlpha (0.045f));
            g.fillRoundedRectangle (b.toFloat(), 6.0f);
        }

        // colour chip
        auto chip = juce::Rectangle<float> ((float) b.getX() + 10.0f, (float) b.getCentreY() - 7.0f, 14.0f, 14.0f);
        g.setColour (selected ? col : col.withAlpha (0.88f));
        g.fillRoundedRectangle (chip, 4.0f);

        // order number
        g.setFont (theme::font (10.0f, true));
        g.setColour (selected ? col : theme::textFaint);
        g.drawText (juce::String (uiIndex + 1), b.withTrimmedLeft (32).withWidth (24), juce::Justification::centredLeft, false);

        // per-row delete button ("x") sits at the far right; badges go to its left
        const auto del = deleteRect();
        int right = del.getX() - 4;

        auto drawBadge = [&] (const juce::String& text)
        {
            const int w = (int) std::ceil (theme::textWidth (text, 9.0f, true)) + 10;
            auto br = juce::Rectangle<int> (right - w, b.getCentreY() - 8, w, 16);
            g.setColour (col.withAlpha (0.88f));
            g.fillRoundedRectangle (br.toFloat(), 4.0f);
            g.setColour (juce::Colour (0xFF15171A));
            g.setFont (theme::font (9.0f, true));
            g.drawText (text, br, juce::Justification::centred, false);
            right -= w + 4;
        };

        if (slot.params.gate.load())                    drawBadge ("GATE");
        if (slot.params.mode.load() == 1)               drawBadge ("STRETCH");
        if (slot.params.reverse.load())                 drawBadge ("REV");

        // file name
        const int nameX = b.getX() + 60;
        const int nameW = juce::jmax (10, right - nameX - 2);
        g.setFont (theme::font (12.0f, selected));
        g.setColour (selected ? theme::text : (hover || playing ? theme::text : theme::textDim.brighter (0.25f)));
        g.drawText (slot.fileName, juce::Rectangle<int> (nameX, b.getY(), nameW, b.getHeight()), juce::Justification::centredLeft, true);

        // delete button ("x")
        const auto dr = del.toFloat();

        if (deleteHover)
        {
            g.setColour (theme::danger.withAlpha (0.92f));
            g.fillRoundedRectangle (dr, 5.0f);
        }

        const float cx = dr.getCentreX();
        const float cy = dr.getCentreY();
        const float q = 4.0f;

        juce::Colour xCol;
        if (deleteHover)                    xCol = juce::Colour (0xFF15171A);
        else if (hover || selected)         xCol = theme::textDim.brighter (0.2f);
        else                                xCol = theme::textFaint;

        g.setColour (xCol);
        g.drawLine (cx - q, cy - q, cx + q, cy + q, 1.9f);
        g.drawLine (cx + q, cy - q, cx - q, cy + q, 1.9f);
    }

    /** Square area of the per-row delete button ("x"), at the far right of the row. */
    juce::Rectangle<int> deleteRect() const noexcept
    {
        return { getWidth() - 30, (getHeight() - 22) / 2, 22, 22 };
    }

    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }

    void mouseExit (const juce::MouseEvent&) override
    {
        hover = false;
        deleteHover = false;
        if (! dragging)
            dragPressed = false;
        repaint();
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool nowHot = uiIndex >= 0 && deleteRect().contains (e.getPosition());
        if (nowHot != deleteHover)
        {
            deleteHover = nowHot;
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (owner == nullptr || uiIndex < 0)
            return;

        if (e.mods.isPopupMenu())
        {
            owner->rowMenu (uiIndex);
            return;
        }

        // The per-row "x" acts on press, so nothing has to be remembered until mouse-up
        // (the row can be recycled by the list refresh right after the removal).
        if (deleteRect().contains (e.getPosition()))
        {
            owner->rowDelete (uiIndex);
            return;
        }

        // otherwise: potential click (select + audition) or start of a drag-to-reorder gesture
        dragPressed = true;
        dragging = false;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (owner == nullptr || uiIndex < 0 || ! dragPressed)
            return;

        if (! dragging)
        {
            if (e.getDistanceFromDragStart() < 5)
                return;

            dragging = true;
            owner->dragReorderBegin (uiIndex);
        }

        owner->dragReorderMove (this, e.getPosition());
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (owner == nullptr || uiIndex < 0)
            return;

        const bool wasDragging = dragging;
        dragging = false;
        dragPressed = false;

        if (wasDragging)
        {
            owner->dragReorderEnd (true);
            return;
        }

        if (e.mods.isPopupMenu())
            return;

        const bool overRow = getLocalBounds().contains (e.getPosition());

        // A release over the "x" area never selects/auditions (it either deleted on press
        // or the press started somewhere else).
        if (e.mouseWasClicked() && overRow && ! deleteRect().contains (e.getPosition()))
            owner->rowClicked (uiIndex);
    }

    SampleListPanel* owner = nullptr;
    int uiIndex = -1;
    bool selected = false, playing = false, hover = false;
    bool deleteHover = false;
    bool dragPressed = false, dragging = false, anyDragging = false;
};

// ================================================================================================
// Content (hosted in the viewport)
// ================================================================================================

class SampleListPanel::Content : public juce::Component
{
public:
    explicit Content (SampleListPanel& o) : owner (o)
    {
        for (auto& r : rows)
        {
            r = std::make_unique<Row>();
            r->owner = &owner;
            addChildComponent (*r);
        }
    }

    void refreshRows()
    {
        const int count = owner.engine.getNumSlots();
        for (int i = 0; i < shotsampler::kMaxSlots; ++i)
        {
            auto& r = *rows[(size_t) i];
            r.uiIndex = i < count ? i : -1;
            r.selected = (i < count && i == owner.selected);
            r.playing = (i < count && i == owner.playing);
            r.deleteHover = false;
            r.dragPressed = false;
            r.dragging = (i < count && i == owner.reorderFrom);
            r.anyDragging = (owner.reorderFrom >= 0);
            r.setVisible (i < count);
            r.repaint();
        }
    }

    /** Visual feedback while dragging a row: lifted source row + insertion line at 'gap'. */
    void setDragState (int from, int gap)
    {
        if (from < 0)
        {
            // read the panel state once it has been reset
            for (auto& r : rows)
            {
                r->dragging = false;
                r->anyDragging = false;
                r->repaint();
            }
        }
        else
        {
            for (int i = 0; i < shotsampler::kMaxSlots; ++i)
            {
                rows[(size_t) i]->dragging = (i == from);
                rows[(size_t) i]->anyDragging = true;
                rows[(size_t) i]->repaint();
            }
        }

        dragGap = from < 0 ? -1 : gap;
        repaint();
    }

    void layout (int width, int count)
    {
        setSize (juce::jmax (60, width), juce::jmax (1, count) * kRowHeight);
        for (int i = 0; i < count; ++i)
            rows[(size_t) i]->setBounds (0, i * kRowHeight, getWidth(), kRowHeight);
    }

    void paint (juce::Graphics& g) override
    {
        if (dragGap >= 0)
        {
            // insertion line between rows (drawn in the gap left by the row margins)
            const float y = (float) dragGap * (float) kRowHeight;
            g.setColour (theme::accent);
            g.fillRoundedRectangle (6.0f, y - 1.5f, (float) juce::jmax (10, getWidth() - 12), 3.0f, 1.5f);
        }
    }

    static constexpr int kRowHeight = 38;

    SampleListPanel& owner;
    std::array<std::unique_ptr<Row>, shotsampler::kMaxSlots> rows;
    int dragGap = -1;
};

// ================================================================================================
// Panel
// ================================================================================================

SampleListPanel::SampleListPanel (shotsampler::Engine& e)
    : engine (e),
      addButton (theme::u8 ("+ A\u00F1adir"), theme::accent),
      clearButton (theme::u8 ("Quitar todo"), juce::Colour (0xFF262B33), theme::text)
{
    content = std::make_unique<Content> (*this);

    addAndMakeVisible (viewport);
    viewport.setViewedComponent (content.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (6);
    viewport.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, theme::stroke.brighter (0.25f));
    viewport.getVerticalScrollBar().setColour (juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);
    viewport.getVerticalScrollBar().setColour (juce::ScrollBar::backgroundColourId, juce::Colours::transparentBlack);

    addAndMakeVisible (addButton);
    addButton.onClick = [this] { if (onAddClicked != nullptr) onAddClicked(); };

    addAndMakeVisible (clearButton);
    clearButton.onClick = [this] { if (onClearAll != nullptr) onClearAll(); };
    clearButton.setControlEnabled (false);
}

SampleListPanel::~SampleListPanel()
{
    viewport.setViewedComponent (nullptr, false);
}

void SampleListPanel::refresh()
{
    content->refreshRows();
    layoutRows();
    clearButton.setControlEnabled (engine.getNumSlots() > 0);
    repaint();
}

void SampleListPanel::layoutRows()
{
    const int count = engine.getNumSlots();
    content->layout (viewport.getMaximumVisibleWidth(), count);
    content->layout (viewport.getMaximumVisibleWidth(), count);   // settle after a scrollbar appears
}

void SampleListPanel::setSelected (int uiIndex)
{
    if (selected == uiIndex)
        return;

    selected = uiIndex;
    content->refreshRows();
    repaint();
}

void SampleListPanel::setPlayingSlot (int uiIndex)
{
    if (playing == uiIndex)
        return;

    playing = uiIndex;
    content->refreshRows();
}

void SampleListPanel::rowClicked (int uiIndex)
{
    if (onRowClicked != nullptr)
        onRowClicked (uiIndex);
}

void SampleListPanel::rowMenu (int uiIndex)
{
    if (onRowMenu != nullptr)
        onRowMenu (uiIndex);
}

void SampleListPanel::rowDelete (int uiIndex)
{
    if (onRowDelete != nullptr)
        onRowDelete (uiIndex);
}

// ================================================================================================
// Drag to reorder
// ================================================================================================

void SampleListPanel::dragReorderBegin (int uiIndex)
{
    reorderFrom = uiIndex;
    reorderGap = uiIndex;
    content->setDragState (reorderFrom, reorderGap);
    repaint();
}

void SampleListPanel::dragReorderMove (juce::Component* row, juce::Point<int> rowLocalPos)
{
    if (reorderFrom < 0 || row == nullptr)
        return;

    const int count = engine.getNumSlots();
    const auto contentPos = content->getLocalPoint (row, rowLocalPos);
    const auto vpPos = viewport.getLocalPoint (row, rowLocalPos);

    // auto-scroll when the pointer approaches the top/bottom edge of the viewport
    const int y = viewport.getViewPositionY();
    const int maxY = juce::jmax (0, content->getHeight() - viewport.getHeight());
    int newY = y;

    if (vpPos.y < 30)                       newY = juce::jmax (0, y - 16);
    else if (vpPos.y > viewport.getHeight() - 30) newY = juce::jmin (maxY, y + 16);

    if (newY != y)
        viewport.setViewPosition (0, newY);

    // insertion gap: top half of a row -> before it, bottom half -> after it
    int gap = (int) std::floor (((float) contentPos.y + 0.5f * (float) Content::kRowHeight) / (float) Content::kRowHeight);
    gap = juce::jlimit (0, count, gap);

    if (gap != reorderGap)
    {
        reorderGap = gap;
        content->setDragState (reorderFrom, reorderGap);
    }
}

void SampleListPanel::dragReorderEnd (bool commit)
{
    const int from = reorderFrom;
    const int gap = reorderGap;

    reorderFrom = -1;
    reorderGap = -1;
    content->setDragState (-1, -1);

    if (! commit || from < 0)
        return;

    int to = gap;
    if (to > from)
        --to;
    to = juce::jlimit (0, juce::jmax (0, engine.getNumSlots() - 1), to);

    if (to != from && onReorder != nullptr)
        onReorder (from, to);
}

void SampleListPanel::resized()
{
    auto b = getLocalBounds();
    addButton.setBounds (b.getRight() - 92, 10, 80, 24);
    clearButton.setBounds (b.getRight() - 92 - 6 - 88, 10, 88, 24);
    viewport.setBounds (b.withTrimmedTop (44).reduced (8, 0).withTrimmedBottom (8));
    layoutRows();
}

void SampleListPanel::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    g.setColour (theme::panel);
    g.fillRoundedRectangle (bounds, 10.0f);
    g.setColour (theme::strokeSoft);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 9.5f, 1.0f);

    // header
    g.setFont (theme::font (11.0f, true));
    g.setColour (theme::textDim);
    g.drawText ("SAMPLES", 16, 14, 70, 16, juce::Justification::centredLeft, false);

    g.setColour (engine.getNumSlots() > 0 ? theme::accent : theme::textFaint);
    g.drawText (juce::String (engine.getNumSlots()) + " / " + juce::String (shotsampler::kMaxSlots),
                80, 14, 44, 16, juce::Justification::centredLeft, false);

    g.setColour (theme::strokeSoft);
    g.fillRect (12, 42, getWidth() - 24, 1);

    if (engine.getNumSlots() == 0)
    {
        auto area = getLocalBounds().withTrimmedTop (110).withHeight (70);
        g.setFont (theme::font (12.5f, true));
        g.setColour (theme::textDim);
        g.drawText (theme::u8 ("A\u00FAn no hay samples"), area.removeFromTop (22), juce::Justification::centred, false);
        g.setFont (theme::font (10.5f));
        g.setColour (theme::textFaint);
        g.drawText (theme::u8 ("Arrastra archivos aqu\u00ED o pulsa A\u00F1adir"), area.removeFromTop (18), juce::Justification::centred, false);
    }
}
