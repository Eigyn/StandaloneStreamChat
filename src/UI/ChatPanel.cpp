#include "UI/ChatPanel.hpp"
#include "Chat/ChatManager.hpp"
#include "Chat/ThirdPartyEmotes.hpp"
#include "Requests/SongRequestManager.hpp"
#include "Songs/MenuState.hpp"
#include "Config.hpp"
#include "logging.hpp"

#include "UI/EmoteAtlas.hpp"
#include "UI/HexColor.hpp"
#include "UI/Icons.hpp"
#include "UI/PlatformTag.hpp"
#include "UI/RichText.hpp"
#include "UI/TextureLibrary.hpp"
#include "UI/ViewerCountView.hpp"

#include "bsml/shared/BSML-Lite.hpp"
#include "bsml/shared/Helpers/delegates.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "bsml/shared/Helpers/utilities.hpp"

#include "HMUI/CurvedCanvasSettings.hpp"
#include "HMUI/CurvedTextMeshPro.hpp"
#include "TMPro/TMP_SubMeshUI.hpp"
#include "UnityEngine/Mesh.hpp"
#include "UnityEngine/Sprite.hpp"
#include "UnityEngine/UI/CanvasScaler.hpp"
#include "UnityEngine/UI/Image.hpp"
#include "UnityEngine/Vector4.hpp"
#include "UnityEngine/EventSystems/BaseInputModule.hpp"
#include "UnityEngine/EventSystems/EventSystem.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Time.hpp"
#include "VRUIControls/VRInputModule.hpp"
#include "VRUIControls/VRPointer.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/Transform.hpp"
#include "UnityEngine/TextAnchor.hpp"
#include "UnityEngine/UI/Button.hpp"
#include "UnityEngine/UI/ContentSizeFitter.hpp"
#include "UnityEngine/UI/HorizontalLayoutGroup.hpp"
#include "UnityEngine/UI/LayoutRebuilder.hpp"
#include "UnityEngine/UI/LayoutUtility.hpp"
#include "UnityEngine/UI/RectMask2D.hpp"
#include "UnityEngine/UI/VerticalLayoutGroup.hpp"
#include "UnityEngine/Events/UnityAction.hpp"
#include "UnityEngine/Vector3.hpp"
#include "UnityEngine/Bounds.hpp"
#include "UnityEngine/Rect.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextOverflowModes.hpp"
#include "Compat.hpp"
#include "TMPro/FontStyles.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <span>

DEFINE_TYPE(StandaloneStreamChat, ChatPanel);

namespace {
    using namespace StandaloneStreamChat;
    using Chat::ChatMessage;
    using Chat::ChatPlatform;

    // Only the newest messages can fit on the panel; cap the rows kept.
    constexpr size_t DefaultRenderedMessages = 40;
    constexpr float RowSpacing = 0.6f;
    // FitRowHeights grows a row past TMP's layout height by at most this
    // many font sizes, or this share of the row, whichever is more.
    constexpr float MaxRowGrowthLines = 2.0f;
    constexpr float MaxRowGrowthShare = 0.5f;

    using UI::Escape;

    UnityW<ChatPanel> instance;

    // Name colors come from IRC tags; only accept plain #RRGGBB.
    std::string SafeColor(ChatMessage const& m) {
        auto const& c = m.color;
        bool valid = c.size() == 7 && c[0] == '#';
        for (size_t i = 1; valid && i < c.size(); i++)
            valid = std::isxdigit(static_cast<unsigned char>(c[i]));
        return valid ? c : Chat::NameColorFor(m.author);
    }

    std::string_view IconName(ChatPlatform platform) {
        switch (platform) {
            case ChatPlatform::Twitch:
                return "twitch";
            case ChatPlatform::YouTube:
                return "youtube";
            case ChatPlatform::Kick:
                return "kick";
            case ChatPlatform::System:
                break;
        }
        return "";
    }

    // Appends chat text, escaped, with any BTTV/FFZ/7TV emote words (whole,
    // space-separated, exact case) swapped for their images once loaded.
    void AppendText(std::string& line, std::string_view text, Chat::ThirdPartyEmotes::EmoteMap const& extra, bool& waiting) {
        if (extra.empty()) {
            line += Escape(text);
            return;
        }
        auto& atlas = UI::EmoteAtlas::Instance();
        size_t written = 0;  // text before this has been appended
        for (size_t start = 0; start < text.size();) {
            if (text[start] == ' ') {
                start++;
                continue;
            }
            size_t end = std::min(text.find(' ', start), text.size());
            auto word = text.substr(start, end - start);
            if (auto it = extra.find(std::string(word)); it != extra.end()) {
                std::string tag;
                auto status = atlas.Append(tag, {std::string(word), it->second.key, it->second.url, it->second.animatedUrl});
                if (status == UI::EmoteAtlas::Status::Ready) {
                    if (start > written)
                        line += Escape(text.substr(written, start - written));
                    line += tag;
                    written = end;
                } else {
                    waiting |= status == UI::EmoteAtlas::Status::Loading;
                }
            }
            start = end;
        }
        if (written < text.size())
            line += Escape(text.substr(written));
    }

    // A message's rich text for its row. Chat text is escaped; icons and
    // emotes are sprite tags from the emote atlas. `waiting` comes back true
    // when an emote image is still downloading (its name shows meanwhile).
    std::string RowText(ChatMessage const& m, bool& waiting, int& prefixLength) {
        waiting = false;
        if (m.platform == ChatPlatform::System)
            return "<color=" + (m.color.empty() ? std::string("#AAAAAA") : m.color) + "><i>" + Escape(m.text) + "</i></color>";

        auto const& config = GetConfig();
        auto& atlas = UI::EmoteAtlas::Instance();
        std::string line;
        if (config.showPlatformIcons) {
            // [T]/[Y]/[K] and [B]/[M] text tags stand in for any icon that failed to load.
            auto platform = atlas.IconTag(IconName(m.platform));
            line += platform.empty() ? std::string(UI::PlatformTag(m.platform)) : platform + " ";
            if (!m.badges.empty()) {
                auto badges = Chat::ThirdPartyEmotes::Instance().Badges();
                for (auto const& badge : m.badges) {
                    auto url = badge.imageUrl;
                    if (url.empty() && m.platform == ChatPlatform::Twitch) {
                        auto found = badges->find(badge.id + "/" + badge.version);
                        if (found != badges->end()) url = found->second;
                    }
                    if (!url.empty()) {
                        auto key = "badge:" + std::to_string(static_cast<int>(m.platform)) + ":" + Chat::StableKey(url);
                        auto status = atlas.Append(line, {badge.label, key, url});
                        if (status == UI::EmoteAtlas::Status::Ready) { line += " "; continue; }
                        waiting |= status == UI::EmoteAtlas::Status::Loading;
                    }
                    // Without an image of its own, a broadcaster or moderator
                    // badge uses the built-in icon; any other badge is left out
                    // rather than shown as its name.
                    bool broadcaster = badge.id == "broadcaster" || badge.id == "OWNER";
                    bool moderator = badge.id == "moderator" || badge.id == "MODERATOR";
                    if (!broadcaster && !moderator)
                        continue;
                    auto tag = atlas.IconTag(broadcaster ? "broadcaster" : "moderator");
                    if (!tag.empty())
                        line += tag + " ";
                    else
                        line += broadcaster ? "<color=#E91916>[B]</color> " : "<color=#00AD03>[M]</color> ";
                }
            } else if (m.isBroadcaster || m.isModerator) {
                auto badge = atlas.IconTag(m.isBroadcaster ? "broadcaster" : "moderator");
                if (!badge.empty())
                    line += badge + " ";
                else
                    line += m.isBroadcaster ? "<color=#E91916>[B]</color> " : "<color=#00AD03>[M]</color> ";
            }
        }

        prefixLength = static_cast<int>(line.size());
        auto color = SafeColor(m);
        line += "<color=" + color + "><b>" + Escape(m.author) + "</b></color>";
        line += m.isAction ? " <color=" + color + "><i>" : ": ";
        if (m.isDeleted)
            return line + "<color=#AAAAAA><i>[message deleted]</i></color>";
        if (m.bits)
            line += "<color=#BA84FF><b>" + std::to_string(m.bits) + " Bits</b></color> ";
        static Chat::ThirdPartyEmotes::EmoteMap const none;
        auto extraSet = config.emojiImages ? Chat::ThirdPartyEmotes::Instance().Snapshot() : nullptr;
        auto const& extra = extraSet ? *extraSet : none;
        if (m.segments.empty()) {
            AppendText(line, m.text, extra, waiting);
        } else {
            for (auto const& segment : m.segments) {
                if (!segment.IsEmote()) {
                    AppendText(line, segment.text, extra, waiting);
                    continue;
                }
                if (config.emojiImages) {
                    auto status = atlas.Append(line, segment);
                    if (status == UI::EmoteAtlas::Status::Ready)
                        continue;
                    waiting |= status == UI::EmoteAtlas::Status::Loading;
                }
                line += Escape(segment.text);
            }
        }
        if (m.isAction)
            line += "</i></color>";
        return line;
    }

    float NormalizeAngle(float degrees) { return degrees > 180.0f ? degrees - 360.0f : degrees; }

    // BSML's floating screens draw their canvas at this many pixels per unit.
    constexpr float FallbackReferencePixelsPerUnit = 10.0f;

    // Read from the canvas scaler BSML configures, not the canvas: the scaler
    // only hands its value to the canvas on its next update, so right after
    // the screen is made the canvas still has Unity's default of 100, which
    // drew the corners a tenth of their size until something re-applied them.
    float ReferencePixelsPerUnit(HMUI::ImageView* image) {
        auto scaler = image->GetComponentInParent<UnityEngine::UI::CanvasScaler*>();
        float reference = scaler ? scaler->get_referencePixelsPerUnit() : 0.0f;
        return reference > 0.0f ? reference : FallbackReferencePixelsPerUnit;
    }

    // The corner size BSML's own backdrop sprite draws, in panel units, so
    // the Corners setting starts out matching the panel's old look.
    float BsmlCornerRadius(HMUI::ImageView* background) {
        constexpr float Fallback = 3.0f;
        auto sprite = background->get_sprite();
        if (!sprite || sprite->get_pixelsPerUnit() <= 0.0f)
            return Fallback;
        float pixelsPerUnit = sprite->get_pixelsPerUnit() / ReferencePixelsPerUnit(background) * background->get_pixelsPerUnitMultiplier();
        float radius = pixelsPerUnit > 0.0f ? sprite->get_border().x / pixelsPerUnit : 0.0f;
        INFO("Panel backdrop {}: border {} px at {} px/unit = {} unit corners", static_cast<std::string>(sprite->get_name()), sprite->get_border().x,
             pixelsPerUnit, radius);
        if (radius <= 0.0f)
            return Fallback;
        return std::clamp(std::round(radius * 2.0f) / 2.0f, 0.5f, 10.0f);
    }

    // With the curve off the game stops writing a text's bend (uv3) but leaves
    // the last one in its meshes, so icons, badges and emotes stayed bent.
    void ClearBend(HMUI::CurvedTextMeshPro* text) {
        auto clear = [](UnityW<UnityEngine::Mesh> mesh) {
            if (int count = mesh ? mesh->get_vertexCount() : 0; count > 0)
                mesh->set_uv3(ArrayW<UnityEngine::Vector2>(static_cast<size_t>(count)));
        };
        clear(text->get_mesh());
        for (auto part : text->m_subTextObjects) {
            if (part)
                clear(part->get_mesh());
        }
    }

    // While the Positions settings page is open, a drag only moves the panel.
    bool positioning = false;

    // Saves the panel's pose as the menu's, or (`playing`) as the one for songs.
    void SavePanelTransform(UnityEngine::Transform* transform, bool playing) {
        auto& config = GetConfig();
        auto position = transform->get_position();
        auto euler = transform->get_eulerAngles();
        (playing ? config.playingPositionX : config.positionX) = position.x;
        (playing ? config.playingPositionY : config.positionY) = position.y;
        (playing ? config.playingPositionZ : config.positionZ) = position.z;
        (playing ? config.playingRotationX : config.rotationX) = NormalizeAngle(euler.x);
        (playing ? config.playingRotationY : config.rotationY) = NormalizeAngle(euler.y);
        if (playing)
            config.separatePlayingPosition = true;
        SaveConfig();
    }

    // Side button column, in panel units.
    constexpr float SideButtonSize = 7.0f;
    constexpr float SideButtonGap = 1.2f;
    constexpr float SideButtonTop = -2.4f;
    constexpr int SideButtonCount = 3;
    // How far the column reaches left of the panel, and down from its top.
    constexpr float SideColumnWidth = SideButtonGap + SideButtonSize;
    constexpr float SideColumnHeight = -SideButtonTop + SideButtonCount * SideButtonSize + (SideButtonCount - 1) * SideButtonGap;

    // On a curved canvas the game's pointer finds nothing outside the
    // canvas's rectangle (VRGraphicRaycaster checks it before any element;
    // on a flat one it doesn't), so the screen keeps room for the button
    // column on the left and the request scroll strip on the right. The same
    // margin goes on both sides so the panel stays centred on the curve.
    constexpr float HitSlack = 1.0f;
    constexpr float HorizontalHitMargin =
        std::max(SideColumnWidth, RequestListLayout::ScrollStripGap + RequestListLayout::ScrollStripWidth) + HitSlack;

    // The floating screen's size for a panel of this size: the panel plus
    // the margins above, and height too if the column reaches below it.
    UnityEngine::Vector2 ScreenSizeFor(float panelWidth, float panelHeight) {
        float verticalMargin = std::max(0.0f, SideColumnHeight + HitSlack - panelHeight);
        return {panelWidth + 2.0f * HorizontalHitMargin, panelHeight + 2.0f * verticalMargin};
    }

    void Stretch(UnityEngine::RectTransform* rect) {
        rect->set_anchorMin({0.0f, 0.0f});
        rect->set_anchorMax({1.0f, 1.0f});
        rect->set_offsetMin({0.0f, 0.0f});
        rect->set_offsetMax({0.0f, 0.0f});
    }

    // Viewer strip in a band across the top; the feed starts below it.
    constexpr float ViewerStripTopInset = 2.3f;
    constexpr float ViewerStripHeight = 8.0f;
    constexpr float ViewerStripRightInset = 5.0f;
    constexpr float ContentTopGap = 1.0f;
    constexpr float ContentInset = 2.0f;  // feed margin when there's no strip
    constexpr ChatPlatform ViewerPlatforms[] = {ChatPlatform::Twitch, ChatPlatform::YouTube, ChatPlatform::Kick};

    // "Requests (N)" sits at the left of the top band, clear of the counts.
    constexpr float RequestsLabelLeftInset = 3.0f;
    constexpr float RequestsLabelFontSize = 3.6f;
    UnityEngine::Color const RequestsModeTint(1.0f, 0.82f, 0.29f, 1.0f);

    // A platform gets a count only if it would actually connect.
    bool PlatformActive(Config const& config, ChatPlatform platform) {
        switch (platform) {
            case ChatPlatform::Twitch:
                return config.enableTwitch && !config.twitchChannel.empty();
            case ChatPlatform::YouTube:
                return config.enableYouTube && !config.youTubeChannel.empty();
            case ChatPlatform::Kick:
                return config.enableKick && !config.kickChannel.empty();
            case ChatPlatform::System:
                break;
        }
        return false;
    }
}

namespace StandaloneStreamChat {
    void ChatPanel::EnsureCreated() {
        if (instance)
            return;

        // No BSML handle: the panel moves itself (see OnPointerDown), and the
        // handle's collider would only stop the pointer reaching the backdrop.
        auto const& config = GetConfig();
        auto screen = BSML::Lite::CreateFloatingScreen(
            ScreenSizeFor(config.panelWidth, config.panelHeight),
            {config.positionX, config.positionY, config.positionZ},
            {config.rotationX, config.rotationY, 0.0f},
            0.0f, true, false);
        auto screenGo = screen->get_gameObject();
        screenGo->set_name("StandaloneStreamChatPanel");
        UnityEngine::Object::DontDestroyOnLoad(screenGo);

        // BSML clips the whole screen to its rect. The feed has its own mask
        // (ChatContent below), so the screen-wide one isn't needed.
        if (auto screenMask = screenGo->GetComponent<UnityEngine::UI::RectMask2D*>())
            screenMask->set_enabled(false);

        // The panel proper, centred on the larger screen (see ScreenSizeFor).
        // Everything below is placed relative to it.
        auto panelGo = UnityEngine::GameObject::New_ctor("PanelArea");
        panelGo->set_layer(screenGo->get_layer());
        auto panelArea = panelGo->AddComponent<UnityEngine::RectTransform*>();
        panelArea->SetParent(screen->get_transform(), false);
        panelArea->set_anchorMin({0.5f, 0.5f});
        panelArea->set_anchorMax({0.5f, 0.5f});
        panelArea->set_pivot({0.5f, 0.5f});
        panelArea->set_anchoredPosition({0.0f, 0.0f});
        panelArea->set_sizeDelta({config.panelWidth, config.panelHeight});

        // BSML's backdrop is the only ImageView so far. It fills the screen,
        // so it moves into the panel area to cover only the panel. Its stock
        // material mostly ignores vertex color, so swap in NoGlow to make the
        // Color setting show. It is also the grab surface:
        // ApplyLockState makes it catch the pointer only while unlocked.
        auto background = screenGo->GetComponentInChildren<HMUI::ImageView*>(true);
        if (background) {
            auto backgroundRect = background->get_rectTransform();
            backgroundRect->SetParent(panelArea, false);
            backgroundRect->SetAsFirstSibling();
            Stretch(backgroundRect);
            background->set_material(BSML::Helpers::GetUINoGlowMat());
            // From here on the panel draws its own rounded backdrop (Corners
            // setting); the first time, start it at BSML's rounding.
            if (GetConfig().cornerRadius < 0.0f) {
                GetConfig().cornerRadius = BsmlCornerRadius(background);
                SaveConfig();
            }
        }

        // The panel texture (ApplyConfig), drawn right over the backdrop. It
        // never takes the pointer, so grabbing still reaches the backdrop.
        auto textureGo = UnityEngine::GameObject::New_ctor("PanelTexture");
        textureGo->set_layer(screenGo->get_layer());
        auto textureRect = textureGo->AddComponent<UnityEngine::RectTransform*>();
        textureRect->SetParent(panelArea, false);
        Stretch(textureRect);
        auto texture = textureGo->AddComponent<HMUI::ImageView*>();
        texture->set_material(BSML::Helpers::GetUINoGlowMat());
        texture->set_raycastTarget(false);
        textureGo->SetActive(false);

        // Clip region for the feed; its top edge moves down when the viewer
        // strip is shown (RefreshViewerStrip).
        auto maskGo = UnityEngine::GameObject::New_ctor("ChatContent");
        auto maskRect = maskGo->AddComponent<UnityEngine::RectTransform*>();
        maskRect->SetParent(panelArea, false);
        maskRect->set_anchorMin({0.0f, 0.0f});
        maskRect->set_anchorMax({1.0f, 1.0f});
        maskRect->set_offsetMin({3.0f, ContentInset});
        maskRect->set_offsetMax({-3.0f, -ContentInset});
        maskGo->AddComponent<UnityEngine::UI::RectMask2D*>();

        // Viewer strip: [icon count] per platform, packed right in the top band.
        auto stripGo = UnityEngine::GameObject::New_ctor("ViewerCounts");
        auto strip = stripGo->AddComponent<UnityEngine::RectTransform*>();
        strip->SetParent(panelArea, false);
        strip->set_anchorMin({0.0f, 1.0f});
        strip->set_anchorMax({1.0f, 1.0f});
        strip->set_pivot({0.5f, 1.0f});
        strip->set_offsetMin({3.0f, -(ViewerStripTopInset + ViewerStripHeight)});
        strip->set_offsetMax({-ViewerStripRightInset, -ViewerStripTopInset});
        auto stripLayout = stripGo->AddComponent<UnityEngine::UI::HorizontalLayoutGroup*>();
        stripLayout->set_childAlignment(UnityEngine::TextAnchor::MiddleRight);
        stripLayout->set_childControlWidth(true);
        stripLayout->set_childControlHeight(true);
        stripLayout->set_childForceExpandWidth(false);
        stripLayout->set_childForceExpandHeight(false);
        stripLayout->set_spacing(3.0f);  // the gap between platforms

        // The feed: rows stacked upward from the bottom edge, growing past the
        // top of the mask as messages arrive.
        auto rowsGo = UnityEngine::GameObject::New_ctor("Rows");
        auto rows = rowsGo->AddComponent<UnityEngine::RectTransform*>();
        rows->SetParent(maskRect, false);
        rows->set_anchorMin({0.0f, 0.0f});
        rows->set_anchorMax({1.0f, 0.0f});
        rows->set_pivot({0.5f, 0.0f});
        rows->set_offsetMin({0.0f, 0.0f});
        rows->set_offsetMax({0.0f, 0.0f});
        auto rowsLayout = rowsGo->AddComponent<UnityEngine::UI::VerticalLayoutGroup*>();
        rowsLayout->set_childAlignment(UnityEngine::TextAnchor::LowerLeft);
        rowsLayout->set_childControlWidth(true);
        rowsLayout->set_childControlHeight(true);
        rowsLayout->set_childForceExpandWidth(true);
        rowsLayout->set_childForceExpandHeight(false);
        rowsLayout->set_spacing(RowSpacing);
        rowsGo->AddComponent<UnityEngine::UI::ContentSizeFitter*>()->set_verticalFit(UnityEngine::UI::ContentSizeFitter::FitMode::PreferredSize);

        auto panel = screenGo->AddComponent<ChatPanel*>();
        panel->_screen = screen;
        panel->_panelArea = panelArea;
        panel->_background = background;
        panel->_texture = texture;
        panel->_rows = rows;
        panel->_rerenderRows = true;
        panel->_curveRadius = -1.0f;
        panel->_content = maskRect;
        panel->_viewerStrip = strip;
        panel->_twitchViewers = ViewerCountView::Create(strip, ChatPlatform::Twitch);
        panel->_youTubeViewers = ViewerCountView::Create(strip, ChatPlatform::YouTube);
        panel->_kickViewers = ViewerCountView::Create(strip, ChatPlatform::Kick);
        panel->_lastVersion = -1;
        instance = panel;

        // Buttons look `instance` up when clicked, so a recreated panel never
        // runs a stale one.
        panel->_lockIcon = panel->CreateSideButton("LockButton", 0, [] {
            if (instance)
                instance->ToggleLock();
        });
        panel->_moveModeIcon = panel->CreateSideButton("MoveModeButton", 1, [] {
            if (instance)
                instance->ToggleMoveMode();
        });
        panel->_requestsIcon = panel->CreateSideButton("RequestsButton", 2, [] {
            if (instance)
                instance->ToggleRequestsMode();
        });

        panel->_requestList = RequestList::Create(maskRect, panelArea, background);
        auto label = BSML::Lite::CreateText(panelArea, "", TMPro::FontStyles::Normal, RequestsLabelFontSize);
        label->set_alignment(TMPro::TextAlignmentOptions::MidlineLeft);
        SetWordWrap(label, false);
        label->set_overflowMode(TMPro::TextOverflowModes::Ellipsis);
        label->set_raycastTarget(false);
        auto labelRect = label->get_rectTransform();
        labelRect->set_anchorMin({0.0f, 1.0f});
        labelRect->set_anchorMax({1.0f, 1.0f});
        labelRect->set_pivot({0.5f, 1.0f});
        labelRect->set_offsetMin({RequestsLabelLeftInset, -(ViewerStripTopInset + ViewerStripHeight)});
        labelRect->set_offsetMax({-ViewerStripRightInset, -ViewerStripTopInset});
        label->get_gameObject()->SetActive(false);
        panel->_requestsLabel = label;
        panel->_requestsMode = false;
        panel->_unreadRequests = Requests::SongRequestManager::Instance().Count() > 0;
        panel->_requestsLabelVersion = -1;
        panel->UpdateRequestsButton();

        panel->ApplyLockState();
        ApplyConfig();
        INFO("Chat panel created");
    }

    HMUI::ImageView* ChatPanel::CreateSideButton(StringW name, int slot, std::function<void()> onClick) {
        // Anchored to the panel's top-left corner, right edge one gap outside
        // it (still on the screen's canvas: see ScreenSizeFor).
        auto go = UnityEngine::GameObject::New_ctor(name);
        auto rect = go->AddComponent<UnityEngine::RectTransform*>();
        rect->SetParent(_panelArea, false);
        rect->set_anchorMin({0.0f, 1.0f});
        rect->set_anchorMax({0.0f, 1.0f});
        rect->set_pivot({1.0f, 1.0f});
        rect->set_anchoredPosition({-SideButtonGap, SideButtonTop - slot * (SideButtonSize + SideButtonGap)});
        rect->set_sizeDelta({SideButtonSize, SideButtonSize});

        auto icon = go->AddComponent<HMUI::ImageView*>();
        icon->set_material(BSML::Helpers::GetUINoGlowMat());
        icon->set_preserveAspect(true);
        icon->set_raycastTarget(true);

        auto button = go->AddComponent<UnityEngine::UI::Button*>();
        button->set_targetGraphic(icon);
        button->get_onClick()->AddListener(BSML::MakeUnityAction(std::move(onClick)));
        return icon;
    }

    // Gold open padlock = movable, dim closed padlock =
    // pinned; the move-mode arrows dim while locked.
    void ChatPanel::ApplyLockState() {
        auto const& config = GetConfig();
        // Unlocked, the backdrop catches the pointer and a press grabs the
        // panel; locked, the pointer passes straight through it.
        if (_background)
            _background->set_raycastTarget(config.panelUnlocked);
        if (!config.panelUnlocked)
            EndGrab();

        _lockIcon->set_sprite(config.panelUnlocked ? UI::Icons::Unlock() : UI::Icons::Lock());
        _lockIcon->set_color(config.panelUnlocked ? UnityEngine::Color(1.0f, 0.85f, 0.3f, 0.95f) : UnityEngine::Color(1.0f, 1.0f, 1.0f, 0.5f));
        _moveModeIcon->set_sprite(UI::Icons::Move(config.panelMoveMode));
        _moveModeIcon->set_color(UnityEngine::Color(0.35f, 0.85f, 1.0f, config.panelUnlocked ? 0.9f : 0.45f));
    }

    void ChatPanel::ToggleLock() {
        auto& config = GetConfig();
        config.panelUnlocked = !config.panelUnlocked;
        SaveConfig();
        ApplyLockState();
    }

    void ChatPanel::ToggleMoveMode() {
        auto& config = GetConfig();
        config.panelMoveMode = (config.panelMoveMode + 1) % 4;
        SaveConfig();
        ApplyLockState();
    }

    // The feed freezes while the request list shows and catches up after.
    void ChatPanel::ToggleRequestsMode() {
        _requestsMode = !_requestsMode;
        if (_requestsMode)
            _unreadRequests = false;
        _rows->get_gameObject()->SetActive(!_requestsMode);
        _requestList->get_gameObject()->SetActive(_requestsMode);
        _requestsLabel->get_gameObject()->SetActive(_requestsMode);
        _requestsLabelVersion = -1;
        _lastVersion = -1;
        _rerenderRows = true;
        if (_requestsMode) UI::EmoteAtlas::Instance().RetainRows({});
        UpdateRequestsButton();
        RefreshViewerStrip();  // the label needs the top band even without counts
    }

    // The request-list icon (marked when there are unseen requests) in chat
    // mode; the gold chat icon in Requests mode.
    void ChatPanel::UpdateRequestsButton() {
        _requestsIcon->set_sprite(_requestsMode ? UI::Icons::ChatMode() : UI::Icons::Requests(_unreadRequests));
        _requestsIcon->set_color(_requestsMode ? RequestsModeTint : UnityEngine::Color(1.0f, 1.0f, 1.0f, 1.0f));
    }

    // Reaches us by bubbling up from the backdrop (the buttons handle their own
    // presses), so any press on the panel area while unlocked starts a drag.
    // Same grab math as BSML's FloatingScreenHandle.
    void ChatPanel::OnPointerDown(UnityEngine::EventSystems::PointerEventData*) {
        if (!GetConfig().panelUnlocked)
            return;
        auto eventSystem = UnityEngine::EventSystems::EventSystem::get_current();
        if (!eventSystem)
            return;
        auto inputModule = TryCast<VRUIControls::VRInputModule>(eventSystem->get_currentInputModule());
        if (!inputModule)
            return;
        auto pointer = inputModule->_vrPointer;
        auto controller = pointer ? pointer->_lastSelectedVrController : nullptr;
        if (!controller)
            return;

        auto anchor = controller->_viewAnchorTransform;
        auto transform = _screen->get_transform();
        _grabController = controller;
        _grabLocalPosition = anchor->InverseTransformPoint(transform->get_position());
        _grabLocalRotation = UnityEngine::Quaternion::op_Multiply(UnityEngine::Quaternion::Inverse(anchor->get_rotation()), transform->get_rotation());
        _grabStartPosition = transform->get_position();
        _grabStartRotation = transform->get_rotation();
    }

    void ChatPanel::OnPointerUp(UnityEngine::EventSystems::PointerEventData*) { EndGrab(); }

    void ChatPanel::EndGrab() {
        if (!_grabController)
            return;
        _grabController = nullptr;
        ApplyMoveConstraint();
        if (!positioning)
            SavePanelTransform(_screen->get_transform(), _playing);  // in the pause menu: the pose for songs
    }

    // Eases toward where the controller is carrying the panel; the thumbstick
    // pushes it away or pulls it closer, as with BSML's handle.
    void ChatPanel::FollowController() {
        auto anchor = _grabController->_viewAnchorTransform;
        if (!anchor) {
            EndGrab();  // the controller went away mid-drag (scene change)
            return;
        }
        float dt = UnityEngine::Time::get_unscaledDeltaTime();
        _grabLocalPosition = UnityEngine::Vector3::op_Subtraction(
            _grabLocalPosition, UnityEngine::Vector3::op_Multiply(UnityEngine::Vector3::get_forward(), -_grabController->get_thumbstick().y * dt));
        auto targetPosition = anchor->TransformPoint(_grabLocalPosition);
        auto targetRotation = UnityEngine::Quaternion::op_Multiply(anchor->get_rotation(), _grabLocalRotation);

        auto transform = _screen->get_transform();
        transform->SetPositionAndRotation(UnityEngine::Vector3::Lerp(transform->get_position(), targetPosition, 10.0f * dt),
                                          UnityEngine::Quaternion::Lerp(transform->get_rotation(), targetRotation, 5.0f * dt));
        // Only pitch and yaw are saved, so the panel follows a twist of the
        // controller without rolling: what's shown is what comes back next launch.
        auto euler = transform->get_eulerAngles();
        if (euler.z != 0.0f)
            transform->set_eulerAngles({euler.x, euler.y, 0.0f});
        ApplyMoveConstraint();
    }

    void ChatPanel::ApplyMoveConstraint() {
        int mode = GetConfig().panelMoveMode;
        if (mode == 0)
            return;
        auto transform = _screen->get_transform();
        auto position = transform->get_position();
        auto const& start = _grabStartPosition;
        if (mode == 1)
            position = {position.x, start.y, start.z};
        else if (mode == 2)
            position = {start.x, position.y, start.z};
        else
            position = {start.x, start.y, position.z};
        // Keep the starting angle too, so sliding along an axis doesn't also tilt the panel.
        transform->SetPositionAndRotation(position, _grabStartRotation);
    }

    void ChatPanel::ApplyConfig() {
        if (!instance)
            return;
        auto const& config = GetConfig();
        auto panel = instance.ptr();
        UI::EmoteAtlas::Instance().ConfigureAnimations(config.animatedEmotes && config.emojiImages);
        if (!config.showPanel) UI::EmoteAtlas::Instance().RetainRows({});

        float radius = config.curveAmount > 0.0f ? 1200.0f / config.curveAmount : 0.0f;
        bool curveChanged = panel->_curveRadius != radius;
        // Both lay the text out again even where the text itself stays the same.
        bool refit = curveChanged || panel->_panelArea->get_sizeDelta().x != config.panelWidth;

        panel->_screen->set_ScreenSize(ScreenSizeFor(config.panelWidth, config.panelHeight));
        panel->_panelArea->set_sizeDelta({config.panelWidth, config.panelHeight});
        if (panel->_background) {
            auto tint = UI::ColorFromHex(config.backgroundColor, UnityEngine::Color(0.0f, 0.0f, 0.0f, 1.0f));
            tint.a = std::clamp(config.backgroundOpacity, 0.0f, 1.0f);
            panel->_background->set_color(tint);

            // Square corners are a plain white pixel; rounded ones a sliced sprite.
            auto rounded = UI::Icons::RoundedPanel(std::max(0.0f, config.cornerRadius), ReferencePixelsPerUnit(panel->_background));
            panel->_background->set_sprite(rounded ? rounded : BSML::Utilities::ImageResources::GetWhitePixel());
            panel->_background->set_type(rounded ? UnityEngine::UI::Image::Type::Sliced : UnityEngine::UI::Image::Type::Simple);
            panel->_background->set_pixelsPerUnitMultiplier(1.0f);
            panel->_background->set_preserveAspect(false);
        }

        ApplyTexture();
        // SetRadius redraws everything on the panel, even for the same radius.
        if (curveChanged) {
            if (auto canvas = panel->_screen->GetComponentInChildren<HMUI::CurvedCanvasSettings*>(true))
                canvas->SetRadius(radius);
            panel->_curveRadius = radius;
            if (radius == 0.0f) {
                for (auto text : panel->_screen->GetComponentsInChildren<HMUI::CurvedTextMeshPro*>(true))
                    ClearBend(text);
            }
        }

        // Check every row next frame: font, curve, highlight and icon settings
        // all change how a row is drawn. RenderRow skips text that stays the same.
        for (int i = 0, count = refit ? panel->_rows->get_childCount() : 0; i < count; i++)
            panel->_rows->GetChild(i)->GetComponent<ChatRow*>()->_heightChecks = 3;
        panel->_rerenderRows = true;
        panel->_lastVersion = -1;
        auto textMaterial = panel->TextMaterial();
        panel->_requestList->ApplyConfig(textMaterial);
        UnityEngine::Material* labelMaterial = panel->_requestsLabel->get_fontSharedMaterial();
        if (textMaterial && labelMaterial != textMaterial)
            panel->_requestsLabel->set_fontSharedMaterial(textMaterial);
        panel->RefreshViewerStrip();
        if (!config.showPanel)
            panel->EndGrab();  // a hidden panel never gets the release
        panel->get_gameObject()->SetActive(config.showPanel);
    }

    void ChatPanel::ApplyTexture() {
        if (!instance)
            return;
        auto const& config = GetConfig();
        auto texture = instance.ptr()->_texture;
        // Strength up to 1 fades the texture; above 1 the alpha boost is
        // baked in, so translucent art becomes more solid.
        float strength = std::clamp(config.panelTextureOpacity, 0.0f, 3.0f);
        auto fit = UI::PanelTexture::FitFrom(config.panelTextureFit);
        float size = fit == UI::PanelTexture::Fit::Stretch ? 0.0f : config.panelTextureSize;
        UI::PanelTexture::Layout layout{config.panelWidth, config.panelHeight, std::max(0.0f, config.cornerRadius),
                                        fit, size, std::max(1.0f, strength)};
        // Composed again only when the texture or the layout changed.
        auto sprite = strength > 0.0f ? UI::TextureLibrary::PanelSprite(config.panelTexture, layout)
                                      : UI::TextureLibrary::PanelSprite({}, layout);
        texture->set_sprite(sprite);
        texture->set_color(UnityEngine::Color(1.0f, 1.0f, 1.0f, std::min(1.0f, strength)));
        texture->get_gameObject()->SetActive(sprite != nullptr);
    }

    void ChatPanel::RefreshViewerStrip() {
        _nextViewerRefresh = UnityEngine::Time::get_unscaledTime() + 1.0f;
        auto const& config = GetConfig();
        bool anyActive = false;
        for (auto platform : ViewerPlatforms)
            anyActive |= PlatformActive(config, platform);
        bool show = config.showViewerCounts && anyActive;

        _viewerStrip->get_gameObject()->SetActive(show);
        // Requests mode keeps the band for its label even without counts.
        float top = show || _requestsMode ? ViewerStripTopInset + ViewerStripHeight + ContentTopGap : ContentInset;
        _content->set_offsetMax({-3.0f, -top});

        if (show) {
            auto& chat = Chat::ChatManager::Instance();
            auto textMaterial = TextMaterial();
            for (auto [platform, view] : {std::pair{ChatPlatform::Twitch, _twitchViewers}, std::pair{ChatPlatform::YouTube, _youTubeViewers},
                                          std::pair{ChatPlatform::Kick, _kickViewers}}) {
                bool active = PlatformActive(config, platform);
                view->get_gameObject()->SetActive(active);
                if (active)
                    view->Show(chat.Viewers(platform), config.showPlatformIcons, config.viewerCountSize, textMaterial);
            }
        }

        // "Requests (N)" stops short of the counts.
        if (_requestsMode) {
            float rightInset = ViewerStripRightInset;
            if (show) {
                UnityEngine::UI::LayoutRebuilder::ForceRebuildLayoutImmediate(_viewerStrip);
                rightInset += UnityEngine::UI::LayoutUtility::GetPreferredWidth(_viewerStrip) + 1.0f;
            }
            _requestsLabel->get_rectTransform()->set_offsetMax({-rightInset, -ViewerStripTopInset});
        }
    }

    UnityEngine::Material* ChatPanel::TextMaterial() {
        if (!_curvedTextMaterial)
            _curvedTextMaterial = BSML::Helpers::GetMainUIFontMaterial();
        if (!_flatTextMaterial && _curvedTextMaterial) {
            _flatTextMaterial = UnityEngine::Material::New_ctor(_curvedTextMaterial);
            _flatTextMaterial->set_name(_curvedTextMaterial->get_name() + " (StandaloneStreamChat Flat)");
            _flatTextMaterial->DisableKeyword("CURVED");
        }
        return GetConfig().curveAmount > 0.0f ? _curvedTextMaterial : _flatTextMaterial;
    }

    void ChatPanel::SyncRows(std::vector<ChatMessage> const& messages) {
        // Budget for short, single-line messages on tall panels. The history
        // itself bounds the work even for hand-edited sizes.
        auto const& config = GetConfig();
        size_t limit = DefaultRenderedMessages;
        while (limit < messages.size() && limit * (config.fontSize + RowSpacing) < config.panelHeight)
            ++limit;
        size_t first = messages.size() > limit ? messages.size() - limit : 0;
        std::span<ChatMessage const> target(messages.begin() + first, messages.end());
        std::vector<uint64_t> rowIds;
        for (auto const& message : target) rowIds.push_back(message.sequence);
        UI::EmoteAtlas::Instance().RetainRows(rowIds);

        std::vector<ChatRow*> active, spare;
        for (int i = 0, count = _rows->get_childCount(); i < count; i++) {
            auto row = _rows->GetChild(i)->GetComponent<ChatRow*>();
            (row->get_gameObject()->get_activeSelf() ? active : spare).push_back(row);
        }

        // Usually the rows already show a run of `target` and only messages
        // after it are new: keep those rows and recycle the ones scrolled away.
        // Anything else (a channel's messages cleared) rebuilds every row.
        size_t dropped = active.size();
        if (!active.empty() && !target.empty()) {
            auto firstKept = std::find_if(active.begin(), active.end(),
                                          [&](ChatRow* row) { return row->_sequence == static_cast<int64_t>(target.front().sequence); });
            size_t start = firstKept - active.begin();
            size_t kept = active.size() - start;
            bool matches = kept <= target.size();
            for (size_t i = 0; matches && i < kept; i++)
                matches = active[start + i]->_sequence == static_cast<int64_t>(target[i].sequence) &&
                          active[start + i]->_revision == static_cast<int64_t>(target[i].revision);
            if (matches)
                dropped = start;
        }
        // Where they are: moving a row makes Unity lay out the whole feed again.
        for (size_t i = dropped; _rerenderRows && i < active.size(); i++)
            RenderRow(active[i], target[i - dropped]);
        _rerenderRows = false;

        std::deque<ChatRow*> reusable(active.begin(), active.begin() + dropped);
        for (size_t i = active.size() - dropped; i < target.size(); i++) {
            ChatRow* row;
            if (!reusable.empty()) {
                row = reusable.front();
                reusable.pop_front();
            } else if (!spare.empty()) {
                row = spare.back();
                spare.pop_back();
                row->get_gameObject()->SetActive(true);
            } else {
                row = ChatRow::Create(_rows);
            }
            row->get_transform()->SetAsLastSibling();
            RenderRow(row, target[i]);
        }
        for (auto row : reusable)
            row->get_gameObject()->SetActive(false);
        UI::EmoteAtlas::Instance().RetainRows(rowIds);
    }

    void ChatPanel::RenderRow(ChatRow* row, ChatMessage const& message, bool spritesOnly) {
        auto const& config = GetConfig();
        bool waiting = false;
        auto& atlas = UI::EmoteAtlas::Instance();
        atlas.BeginRow(message.sequence);
        int prefixLength = 0;
        auto text = RowText(message, waiting, prefixLength);
        atlas.EndRow();

        row->_prefixLength = prefixLength;
        row->_waitingForEmotes = waiting;
        auto label = row->_text;
        bool sameText = static_cast<std::string>(label->get_text()) == text;
        // Recheck atlas references and pending downloads even when the visible runs didn't change.
        if (spritesOnly && sameText)
            return;
        UnityEngine::Material* current = label->get_fontSharedMaterial();
        auto material = TextMaterial();
        bool newMaterial = material && current != material;
        // Even setting the same sprite asset makes TMP lay the text out again,
        // so leave a label alone unless it changed or still owes a height check.
        if (!sameText || newMaterial || label->get_fontSize() != config.fontSize || row->_heightChecks > 0) {
            label->set_spriteAsset(UI::EmoteAtlas::Instance().SpriteAsset());
            if (newMaterial)
                label->set_fontSharedMaterial(material);
            label->set_fontSize(config.fontSize);
            label->set_text(text);
            // Back to TMP's own height, checked once it has been drawn.
            row->_fit->set_minHeight(-1.0f);
            row->_heightChecks = 3;
            _heightCheckFrames = 3;
        }

        // Highlight Messages: a dark band behind the whole message.
        row->_background->set_enabled(config.highlightMessages || message.isHighlighted || message.isMention);
        auto tint = message.isMention ? UnityEngine::Color(0.55f, 0.12f, 0.20f, 0.35f)
                  : message.isHighlighted ? UnityEngine::Color(0.35f, 0.16f, 0.55f, 0.35f)
                                          : UnityEngine::Color(0.0f, 0.0f, 0.0f, std::clamp(config.highlightOpacity, 0.0f, 1.0f));
        row->_background->set_color(tint);
        row->_sequence = static_cast<int64_t>(message.sequence);
        row->_revision = static_cast<int64_t>(message.revision);
    }

    void ChatPanel::FitRowHeights() {
        for (int i = 0, count = _rows->get_childCount(); i < count; i++) {
            auto row = _rows->GetChild(i)->GetComponent<ChatRow*>();
            if (row->_heightChecks <= 0 || !row->get_gameObject()->get_activeSelf())
                continue;
            row->_heightChecks--;
            // The text sits at the top of its row, so it spills when its lowest
            // glyph ends below the bottom of the text's own rect.
            auto label = row->_text;
            float bottom = label->get_textBounds().get_min().y;
            auto rect = label->get_rectTransform()->get_rect();
            float overflow = rect.get_yMin() - bottom;
            if (overflow <= 0.05f)
                continue;
            // Room for the drawn text plus a little for descenders; the row
            // keeps this until its text changes again. Sprites only add a
            // little per line, so the growth is capped: text that draws far
            // outside its layout (stacked combining marks) can't take over
            // the feed, and the excess stays clipped by its mask.
            float fontSize = label->get_fontSize();
            float growth = std::min(overflow + fontSize * 0.15f, std::max(fontSize * MaxRowGrowthLines, rect.get_height() * MaxRowGrowthShare));
            float needed = rect.get_height() + growth;
            if (needed > row->_fit->get_minHeight()) {
                row->_fit->set_minHeight(needed);
                if (row->_heightChecks == 2)  // log once per render
                    INFO("Chat row grown to fit its text: {:.1f} -> {:.1f}", rect.get_height(), needed);
            }
        }
    }

    void ChatPanel::Recenter() {
        auto& config = GetConfig();
        config.positionX = DefaultPositionX;
        config.positionY = DefaultPositionY;
        config.positionZ = DefaultPositionZ;
        config.rotationX = DefaultRotationX;
        config.rotationY = DefaultRotationY;
        SaveConfig();
        if (instance)
            instance->PlaceForScene();
    }

    void ChatPanel::SetPositioning(bool on) {
        positioning = on;
        // Back to the saved pose, dropping wherever it was dragged meanwhile.
        if (!on && instance) {
            instance->_grabController = nullptr;
            instance->PlaceForScene();
        }
    }

    void ChatPanel::CapturePosition(bool playing) {
        if (instance)
            SavePanelTransform(instance->_screen->get_transform(), playing);
    }

    void ChatPanel::PlaceForScene() {
        auto const& config = GetConfig();
        bool playing = _playing && config.separatePlayingPosition;
        _screen->set_ScreenPosition(playing ? UnityEngine::Vector3(config.playingPositionX, config.playingPositionY, config.playingPositionZ)
                                            : UnityEngine::Vector3(config.positionX, config.positionY, config.positionZ));
        _screen->set_ScreenRotation(UnityEngine::Quaternion::Euler(playing ? config.playingRotationX : config.rotationX,
                                                                   playing ? config.playingRotationY : config.rotationY, 0.0f));
    }

    void ChatPanel::Update() {
        // A song started or ended: move to that scene's pose.
        if (float now = UnityEngine::Time::get_unscaledTime(); now >= _nextSceneCheck) {
            _nextSceneCheck = now + 0.25f;
            if (bool playing = Songs::MenuState::Playing(); playing != _playing) {
                _playing = playing;
                _grabController = nullptr;
                PlaceForScene();
            }
        }
        if (_grabController)
            FollowController();
        if (UnityEngine::Time::get_unscaledTime() >= _nextViewerRefresh)
            RefreshViewerStrip();

        auto& requests = Requests::SongRequestManager::Instance();
        bool added = requests.TakeAdded();
        if (!_requestsMode && (added || _unreadRequests)) {
            bool unread = requests.Count() != 0;
            if (_unreadRequests != unread) {
                _unreadRequests = unread;
                UpdateRequestsButton();
            }
        }
        // Back to the feed once an accepted map opens.
        if (requests.TakeOpened() && _requestsMode)
            ToggleRequestsMode();
        if (_requestsMode) {
            // The list updates itself; only the count in the label is ours.
            if (int version = requests.Version(); version != _requestsLabelVersion) {
                _requestsLabelVersion = version;
                _requestsLabel->set_text(fmt::format("Requests ({})", requests.Count()));
            }
            return;
        }

        // A newly loaded BTTV/FFZ/7TV set can turn words in every row into emotes.
        auto& extraEmotes = Chat::ThirdPartyEmotes::Instance();
        auto& chat = Chat::ChatManager::Instance();
        extraEmotes.EnsureLoaded(GetConfig().twitchChannel, GetConfig().emojiImages, chat.ChannelId(ChatPlatform::Twitch), GetConfig().showPlatformIcons);
        if (extraEmotes.Version() != _emoteSetVersion) {
            _emoteSetVersion = extraEmotes.Version();
            _rerenderRows = true;
            _lastVersion = -1;
        }

        // Before this frame's renders: their text is drawn only after Update.
        if (_heightCheckFrames > 0) {
            --_heightCheckFrames;
            FitRowHeights();
        }

        auto version = chat.Version();
        std::vector<ChatMessage> messages;
        if (version != _lastVersion) {
            messages = chat.Snapshot();
            _lastVersion = version;
            SyncRows(messages);
        }
        bool newSprites = UI::EmoteAtlas::Instance().Pump();
        if (newSprites) {
            if (messages.empty()) messages = chat.Snapshot();
            // Swap emote names for the images that just arrived.
            for (int i = 0, count = _rows->get_childCount(); i < count; i++) {
                auto row = _rows->GetChild(i)->GetComponent<ChatRow*>();
                if (!row->_waitingForEmotes || !row->get_gameObject()->get_activeSelf())
                    continue;
                auto it = std::find_if(messages.begin(), messages.end(),
                                       [row](ChatMessage const& m) { return static_cast<int64_t>(m.sequence) == row->_sequence; });
                if (it != messages.end())
                    RenderRow(row, *it, true);
            }
        }
    }
}
