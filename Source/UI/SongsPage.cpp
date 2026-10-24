#include "SongsPage.h"
#include "Dialogs.h"
#include "Theme.h"

namespace th = miggy::theme;
namespace dlg = miggy::dialogs;

namespace
{
    void styleHeading (juce::Label& l, float size, juce::Colour c)
    {
        l.setFont (th::labelFont (size, true));
        l.setColour (juce::Label::textColourId, c);
    }
}

SongsPage::SongsPage (SongController& c, ToneStrip& strip) : ctl (c), toneStrip (strip)
{
    for (auto* l : { &songList, &toneList, &setSongs })
        addAndMakeVisible (*l);
    for (auto* b : { &newSong, &renameSong, &deleteSong, &songUp, &songDown, &selectSong,
                     &addTone, &removeTone, &toneUp, &toneDown, &useActiveTones, &captureLayout, &clearPedal,
                     &newSet, &renameSet, &deleteSet, &activateSet, &addSetSong, &removeSetSong, &setUp, &setDown })
        addAndMakeVisible (*b);
    for (auto* l : { &detailTitle, &detailInfo, &setListTitle })
        addAndMakeVisible (*l);
    addAndMakeVisible (setListBox);

    styleHeading (detailTitle, 15.0f, th::fgPrimary);
    detailInfo.setFont (th::labelFont (12.0f));
    detailInfo.setColour (juce::Label::textColourId, th::fgSecondary);
    detailInfo.setJustificationType (juce::Justification::topLeft);
    styleHeading (setListTitle, 11.0f, th::fgTertiary);

    songList.onSelectionChanged = [this] { refresh(); };
    songList.onDoubleClicked = [this] (int) { selectSong.triggerClick(); };
    toneList.onSelectionChanged = [this] { if (! refreshing) refresh(); };
    setSongs.onSelectionChanged = [this] { if (! refreshing) refresh(); };
    setListBox.onChange = [this]
    {
        if (refreshing)
            return;
        const int idx = setListBox.getSelectedItemIndex();
        currentSetListId = idx >= 0 && idx < (int) setListIds.size() ? setListIds[(size_t) idx] : juce::String();
        refresh();
    };

    // ---- songs
    newSong.onClick = [this]
    {
        dlg::promptText ("New song", "Song name:", "New song", [this] (const juce::String& name)
        {
            const auto id = ctl.createSong (name);
            if (id.isNotEmpty())
                currentSongId = id;
            refresh();
        });
    };
    renameSong.onClick = [this]
    {
        const auto id = selectedSongId();
        if (const auto* s = ctl.findSong (id))
            dlg::promptText ("Rename song", "New name:", s->name,
                             [this, id] (const juce::String& name) { ctl.renameSong (id, name); });
    };
    deleteSong.onClick = [this]
    {
        const auto id = selectedSongId();
        if (const auto* s = ctl.findSong (id))
            dlg::confirm ("Delete song", "Delete \"" + s->name + "\"? It is also removed from every set list.", "Delete",
                          [this, id] { ctl.deleteSong (id); });
    };
    songUp.onClick   = [this] { ctl.moveSong (selectedSongId(), -1); };
    songDown.onClick = [this] { ctl.moveSong (selectedSongId(), +1); };
    selectSong.onClick = [this] { ctl.selectSong (selectedSongId()); };

    // ---- song detail
    addTone.onClick = [this] { showAddToneMenu(); };
    removeTone.onClick = [this]
    {
        const int row = toneList.getSelectedRow();
        if (const auto* s = ctl.findSong (selectedSongId()); s != nullptr && row >= 0 && row < (int) s->toneIds.size())
        {
            auto ids = s->toneIds;
            ids.erase (ids.begin() + row);
            ctl.setSongToneIds (s->id, ids);
        }
    };
    toneUp.onClick = [this] { moveTone (-1); };
    toneDown.onClick = [this] { moveTone (+1); };
    useActiveTones.onClick = [this]
    {
        if (ctl.findSong (selectedSongId()) != nullptr)
            ctl.setSongToneIds (selectedSongId(), toneStrip.getToneList().getIds());
    };
    captureLayout.onClick = [this]
    {
        if (ctl.findSong (selectedSongId()) != nullptr && onCaptureLayout)
            onCaptureLayout (selectedSongId());
    };
    clearPedal.onClick = [this] { ctl.setSongPedal (selectedSongId(), juce::var()); };

    // ---- set lists
    newSet.onClick = [this]
    {
        dlg::promptText ("New set list", "Set list name:", "New set list", [this] (const juce::String& name)
        {
            const auto id = ctl.createSetList (name);
            if (id.isNotEmpty())
                currentSetListId = id;
            refresh();
        });
    };
    renameSet.onClick = [this]
    {
        const auto id = selectedSetListId();
        if (const auto* l = ctl.findSetList (id))
            dlg::promptText ("Rename set list", "New name:", l->name,
                             [this, id] (const juce::String& name) { ctl.renameSetList (id, name); });
    };
    deleteSet.onClick = [this]
    {
        const auto id = selectedSetListId();
        if (const auto* l = ctl.findSetList (id))
            dlg::confirm ("Delete set list", "Delete \"" + l->name + "\"? The songs themselves are kept.", "Delete",
                          [this, id] { ctl.deleteSetList (id); });
    };
    activateSet.onClick = [this]
    {
        const auto id = selectedSetListId();
        ctl.setActiveSetList (ctl.getActiveSetListId() == id ? juce::String() : id);
    };
    addSetSong.onClick = [this] { showAddSongMenu(); };
    removeSetSong.onClick = [this]
    {
        const auto* l = ctl.findSetList (selectedSetListId());
        const int row = setSongs.getSelectedRow();
        if (l != nullptr && row >= 0 && row < (int) l->songIds.size())
            ctl.removeFromSetList (l->id, l->songIds[(size_t) row]);
    };
    setUp.onClick = [this]   { ctl.moveInSetList (selectedSetListId(), setSongs.getSelectedRow(), setSongs.getSelectedRow() - 1);
                               setSongs.setSelectedRow (setSongs.getSelectedRow() - 1); };
    setDown.onClick = [this] { ctl.moveInSetList (selectedSetListId(), setSongs.getSelectedRow(), setSongs.getSelectedRow() + 1);
                               setSongs.setSelectedRow (setSongs.getSelectedRow() + 1); };

    refresh();
}

juce::String SongsPage::selectedSongId() const
{
    const int row = songList.getSelectedRow();
    if (row >= 0 && row < (int) songRowIds.size())
        return songRowIds[(size_t) row];
    return {};
}

juce::String SongsPage::selectedSetListId() const { return currentSetListId; }

juce::String SongsPage::toneName (const juce::String& id) const
{
    for (const auto& t : toneStrip.getTones())
        if (t.id == id)
            return t.name;
    return {};
}

void SongsPage::moveTone (int dir)
{
    const auto* s = ctl.findSong (selectedSongId());
    const int row = toneList.getSelectedRow();
    const int to = row + dir;
    if (s == nullptr || row < 0 || to < 0 || row >= (int) s->toneIds.size() || to >= (int) s->toneIds.size())
        return;
    auto ids = s->toneIds;
    std::swap (ids[(size_t) row], ids[(size_t) to]);
    const auto sid = s->id;
    ctl.setSongToneIds (sid, ids);
    toneList.setSelectedRow (to);
}

void SongsPage::showAddToneMenu()
{
    const auto* s = ctl.findSong (selectedSongId());
    if (s == nullptr)
        return;
    juce::PopupMenu menu;
    const auto& tones = toneStrip.getTones();
    for (size_t i = 0; i < tones.size(); ++i)
        if (std::find (s->toneIds.begin(), s->toneIds.end(), tones[i].id) == s->toneIds.end())
            menu.addItem (100 + (int) i, tones[i].name);
    if (menu.getNumItems() == 0)
        menu.addItem (1, tones.empty() ? "(no saved tones - save one on the Play screen)" : "(all tones already added)", false);

    const auto sid = s->id;
    juce::Component::SafePointer<SongsPage> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addTone), [safe, sid] (int r)
    {
        if (safe == nullptr || r < 100)
            return;
        const auto& all = safe->toneStrip.getTones();
        const auto* song = safe->ctl.findSong (sid);
        if (song != nullptr && (size_t) (r - 100) < all.size())
        {
            auto ids = song->toneIds;
            ids.push_back (all[(size_t) (r - 100)].id);
            safe->ctl.setSongToneIds (sid, ids);
        }
    });
}

void SongsPage::showAddSongMenu()
{
    const auto* l = ctl.findSetList (selectedSetListId());
    if (l == nullptr)
        return;
    juce::PopupMenu menu;
    const auto& all = ctl.getSongs();
    for (size_t i = 0; i < all.size(); ++i)
        if (! l->contains (all[i].id))
            menu.addItem (100 + (int) i, all[i].name);
    if (menu.getNumItems() == 0)
        menu.addItem (1, all.empty() ? "(no songs yet)" : "(all songs already added)", false);

    const auto lid = l->id;
    juce::Component::SafePointer<SongsPage> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addSetSong), [safe, lid] (int r)
    {
        if (safe == nullptr || r < 100)
            return;
        const auto& songs = safe->ctl.getSongs();
        if ((size_t) (r - 100) < songs.size())
            safe->ctl.addToSetList (lid, songs[(size_t) (r - 100)].id);
    });
}

void SongsPage::refresh()
{
    if (refreshing)
        return;
    refreshing = true;

    // ---- songs
    const auto keepSong = songList.getSelectedRow() >= 0 ? selectedSongId() : currentSongId;
    songRowIds.clear();
    std::vector<ListEditor::Item> items;
    int selRow = -1;
    for (const auto& s : ctl.getSongs())
    {
        const bool active = s.id == ctl.getActiveSongId();
        items.push_back ({ s.name + (active ? "   (active)" : ""), false, active });
        if (s.id == keepSong)
            selRow = (int) songRowIds.size();
        songRowIds.push_back (s.id);
    }
    songList.setItems (std::move (items));
    if (selRow >= 0 && songList.getSelectedRow() != selRow)
        songList.setSelectedRow (selRow);
    currentSongId = selectedSongId();

    // ---- song detail
    const auto* song = ctl.findSong (currentSongId);
    detailTitle.setText (song != nullptr ? song->name : juce::String ("(no song selected)"), juce::dontSendNotification);
    std::vector<ListEditor::Item> toneItems;
    if (song != nullptr)
    {
        for (const auto& id : song->toneIds)
        {
            const auto n = toneName (id);
            toneItems.push_back ({ n.isNotEmpty() ? n : juce::String ("(missing tone)"), n.isEmpty(), false });
        }
        detailInfo.setText ("Sections: " + juce::String (song->hasSections() ? "saved layout" : "default")
                            + "   |   Pedal: " + juce::String (song->hasPedalOverride() ? "song override" : "default layout")
                            + "   |   Tempo: " + juce::String (song->tempo.isObject() ? "set" : "-"),
                            juce::dontSendNotification);
    }
    else
        detailInfo.setText ({}, juce::dontSendNotification);
    toneList.setItems (std::move (toneItems));

    // ---- set lists
    setListIds.clear();
    setListBox.clear (juce::dontSendNotification);
    int sel = -1;
    for (const auto& l : ctl.getSetLists())
    {
        setListIds.push_back (l.id);
        setListBox.addItem (l.name + (l.id == ctl.getActiveSetListId() ? "  [active]" : ""), (int) setListIds.size());
        if (l.id == currentSetListId)
            sel = (int) setListIds.size() - 1;
    }
    if (sel < 0 && ! setListIds.empty())
    {
        const auto it = std::find (setListIds.begin(), setListIds.end(), ctl.getActiveSetListId());
        sel = it != setListIds.end() ? (int) (it - setListIds.begin()) : 0;
    }
    if (sel >= 0)
        setListBox.setSelectedItemIndex (sel, juce::dontSendNotification);
    currentSetListId = sel >= 0 ? setListIds[(size_t) sel] : juce::String();

    const auto* set = ctl.findSetList (currentSetListId);
    std::vector<ListEditor::Item> setItems;
    if (set != nullptr)
        for (const auto& id : set->songIds)   // one row per stored id so row == data index (unknown songs shown dim)
        {
            const auto* s = ctl.findSong (id);
            setItems.push_back ({ juce::String ((int) setItems.size() + 1) + ".  " + (s != nullptr ? s->name : juce::String ("(missing song)")),
                                  s == nullptr, id == ctl.getActiveSongId() });
        }
    setSongs.setItems (std::move (setItems));

    // ---- enablement
    const bool haveSong = song != nullptr;
    for (auto* b : { &renameSong, &deleteSong, &songUp, &songDown, &selectSong, &addTone, &useActiveTones,
                     &captureLayout })
        b->setEnabled (haveSong);
    clearPedal.setEnabled (haveSong && song->hasPedalOverride());
    const int tr = toneList.getSelectedRow();
    removeTone.setEnabled (haveSong && tr >= 0);
    toneUp.setEnabled (haveSong && tr > 0);
    toneDown.setEnabled (haveSong && tr >= 0 && tr < toneList.getNumItems() - 1);

    const bool haveSet = set != nullptr;
    for (auto* b : { &renameSet, &deleteSet, &activateSet, &addSetSong })
        b->setEnabled (haveSet);
    const int sr = setSongs.getSelectedRow();
    removeSetSong.setEnabled (haveSet && sr >= 0);
    setUp.setEnabled (haveSet && sr > 0);
    setDown.setEnabled (haveSet && sr >= 0 && sr < setSongs.getNumItems() - 1);
    activateSet.setButtonText (haveSet && set->id == ctl.getActiveSetListId() ? "Deactivate" : "Make active");

    refreshing = false;
    repaint();
}

void SongsPage::layoutButtons (juce::Rectangle<int> area, std::initializer_list<juce::Component*> buttons, int w)
{
    int x = area.getX(), y = area.getY();
    for (auto* b : buttons)
    {
        if (x + w > area.getRight() && x > area.getX())
        {
            x = area.getX();
            y += 30;
        }
        b->setBounds (x, y, w, 26);
        x += w + 6;
    }
}

void SongsPage::paint (juce::Graphics& g)
{
    g.setColour (th::lineHairline);
    for (int x : dividers)
        g.drawVerticalLine (x, 12.0f, (float) getHeight() - 12.0f);
}

void SongsPage::resized()
{
    auto r = getLocalBounds().reduced (12, 10);
    const int gap = 16;
    const int colW = (r.getWidth() - 2 * gap) / 3;
    auto c1 = r.removeFromLeft (colW);
    r.removeFromLeft (gap);
    auto c2 = r.removeFromLeft (colW);
    r.removeFromLeft (gap);
    auto c3 = r;
    dividers = { c1.getRight() + gap / 2, c2.getRight() + gap / 2 };

    const int btnArea = 64;

    // Column 1
    layoutButtons (c1.removeFromBottom (btnArea), { &newSong, &renameSong, &deleteSong, &songUp, &songDown, &selectSong }, 78);
    c1.removeFromBottom (6);
    songList.setBounds (c1);

    // Column 2
    detailTitle.setBounds (c2.removeFromTop (22));
    detailInfo.setBounds (c2.removeFromTop (34));
    layoutButtons (c2.removeFromBottom (btnArea + 30), { &addTone, &removeTone, &toneUp, &toneDown,
                                                          &useActiveTones, &captureLayout, &clearPedal }, 132);
    c2.removeFromBottom (6);
    toneList.setBounds (c2);

    // Column 3
    setListTitle.setBounds (c3.removeFromTop (18));
    setListBox.setBounds (c3.removeFromTop (28));
    c3.removeFromTop (6);
    layoutButtons (c3.removeFromTop (btnArea - 30), { &newSet, &renameSet, &deleteSet, &activateSet }, 78);
    layoutButtons (c3.removeFromBottom (btnArea - 30), { &addSetSong, &removeSetSong, &setUp, &setDown }, 78);
    c3.removeFromBottom (6);
    setSongs.setBounds (c3);
}
