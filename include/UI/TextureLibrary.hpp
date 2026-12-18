#pragma once

#include "UI/PanelTexture.hpp"

#include "UnityEngine/Sprite.hpp"

#include <filesystem>
#include <string>
#include <vector>

// The textures the panel can wear: the PNGs compiled in from assets/textures,
// then any the user drops into CustomFolder(). Main thread only.
namespace StandaloneStreamChat::UI::TextureLibrary {
    struct Entry {
        std::string id;    // what Config::panelTexture stores
        std::string name;    // the list label
        std::string detail;  // the line under it
    };

    /// Built-in textures, then the custom folder's PNGs by file name. The
    /// folder is read (and created) on first use.
    std::vector<Entry> const& Entries();
    /// Reads the custom folder again and forgets every decoded picture, so a
    /// replaced file shows its new contents.
    void Rescan();
    /// /sdcard/ModData/com.beatgames.beatsaber/Mods/<mod id>/Textures.
    std::filesystem::path CustomFolder();
    void EnsureFolder();
    /// True once loaded or known unreadable, until the next rescan.
    bool PreviewReady(std::string const& id);
    /// A small preview for the list; null if the texture can't be read.
    UnityEngine::Sprite* Thumbnail(std::string const& id);
    /// The picture to draw over a panel of `layout`, composed again only when
    /// the texture or the layout changed. Null for "" or one that can't be read.
    UnityEngine::Sprite* PanelSprite(std::string const& id, PanelTexture::Layout const& layout);
}
