#pragma once

#include "Theme.h"
#include "Widgets.h"
#include "../dsp/Engine.h"
#include <array>
#include <functional>
#include <memory>

// ================================================================================================
// Left panel: header with sample count + "Añadir" button, and a scrollable list of samples.
// ================================================================================================
class SampleListPanel : public juce::Component
{
public:
    explicit SampleListPanel (shotsampler::Engine& engine);
    ~SampleListPanel() override;

    void refresh();
    void setSelected (int uiIndex);
    int getSelected() const noexcept { return selected; }
    void setPlayingSlot (int uiIndex);

    std::function<void (int)> onRowClicked;
    std::function<void (int)> onRowMenu;
    std::function<void (int)> onRowDelete;
    std::function<void()> onAddClicked;
    std::function<void()> onClearAll;
    std::function<void (int fromIndex, int toIndex)> onReorder;   // drag to reorder (final positions)

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    class Row;
    class Content;

    void layoutRows();
    void rowClicked (int uiIndex);
    void rowMenu (int uiIndex);
    void rowDelete (int uiIndex);

    // drag to reorder (called by the rows)
    void dragReorderBegin (int uiIndex);
    void dragReorderMove (juce::Component* row, juce::Point<int> rowLocalPos);
    void dragReorderEnd (bool commit);

    shotsampler::Engine& engine;
    int selected = -1;
    int playing = -1;
    int reorderFrom = -1;      // row being dragged (-1 = none)
    int reorderGap = -1;       // insertion gap (0 .. numRows)

    juce::Viewport viewport;
    std::unique_ptr<Content> content;
    FlatButton addButton;
    FlatButton clearButton;
};
