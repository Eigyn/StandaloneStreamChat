#include "UI/RequestRow.hpp"
#include "UI/Icons.hpp"
#include "UI/RichText.hpp"
#include "Requests/SongRequestManager.hpp"

#include "bsml/shared/BSML-Lite.hpp"
#include "bsml/shared/Helpers/delegates.hpp"
#include "bsml/shared/Helpers/getters.hpp"
#include "bsml/shared/Helpers/utilities.hpp"

#include "TMPro/FontStyles.hpp"
#include "TMPro/TextAlignmentOptions.hpp"
#include "TMPro/TextOverflowModes.hpp"
#include "Compat.hpp"
#include "UnityEngine/Color.hpp"
#include "UnityEngine/Events/UnityAction.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Quaternion.hpp"
#include "UnityEngine/RectTransform.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/UI/Image.hpp"

#include <algorithm>
#include <functional>

DEFINE_TYPE(StandaloneStreamChat, RequestRow);

namespace {
    using namespace StandaloneStreamChat;
    using Requests::RequestStatus;
    using Requests::SongRequest;

    UnityEngine::Color const AcceptTint(0.45f, 0.92f, 0.45f, 1.0f);
    UnityEngine::Color const DenyTint(1.0f, 0.42f, 0.42f, 1.0f);
    UnityEngine::Color const RingTint(1.0f, 0.82f, 0.29f, 0.95f);
    UnityEngine::Color const White(1.0f, 1.0f, 1.0f, 1.0f);

    UnityEngine::GameObject* NewChild(UnityEngine::Transform* parent, StringW name) {
        auto go = UnityEngine::GameObject::New_ctor(name);
        go->AddComponent<UnityEngine::RectTransform*>()->SetParent(parent, false);
        return go;
    }

    HMUI::ImageView* AddImage(UnityEngine::GameObject* go, UnityEngine::Sprite* sprite, UnityEngine::Color color, bool raycastTarget) {
        auto image = go->AddComponent<HMUI::ImageView*>();
        image->set_material(BSML::Helpers::GetUINoGlowMat());
        image->set_sprite(sprite);
        image->set_color(color);
        image->set_preserveAspect(true);
        image->set_raycastTarget(raycastTarget);
        return image;
    }

    // Size the hit area and graphic together, including on the first frame of a reused row.
    void PlaceSquare(HMUI::ImageView* image, bool onRight, float inset, float side) {
        auto rect = image->get_rectTransform();
        float anchor = onRight ? 1.0f : 0.0f;
        rect->set_anchorMin({anchor, 0.5f});
        rect->set_anchorMax({anchor, 0.5f});
        rect->set_pivot({0.5f, 0.5f});
        rect->set_sizeDelta({side, side});
        float center = inset + side * 0.5f;
        rect->set_anchoredPosition({onRight ? -center : center, 0.0f});
    }

    UnityEngine::UI::Button* MakeButton(UnityEngine::Transform* parent, StringW name, UnityEngine::Sprite* sprite, UnityEngine::Color tint,
                                        HMUI::ImageView*& icon, std::function<void()> onClick) {
        auto go = NewChild(parent, name);
        icon = AddImage(go, sprite, tint, true);
        auto button = go->AddComponent<UnityEngine::UI::Button*>();
        button->set_targetGraphic(icon);
        button->get_onClick()->AddListener(BSML::MakeUnityAction(std::move(onClick)));
        return button;
    }

    void SetEnabled(UnityEngine::UI::Button* button, HMUI::ImageView* icon, UnityEngine::Color tint, bool enabled) {
        button->set_interactable(enabled);
        icon->set_color(enabled ? tint : UnityEngine::Color(tint.r, tint.g, tint.b, 0.35f));
    }

    bool Busy(RequestStatus status) {
        return Requests::IsInProgress(status);
    }

    // Busy steps without a percentage, shown with a spinning ring.
    bool Spins(int status) {
        return status == static_cast<int>(RequestStatus::Preparing) || status == static_cast<int>(RequestStatus::Installing) ||
               status == static_cast<int>(RequestStatus::Selecting);
    }

    bool Acceptable(int status) {
        return status == static_cast<int>(RequestStatus::Ready) || status == static_cast<int>(RequestStatus::Installed) ||
               status == static_cast<int>(RequestStatus::Failed);
    }

    // The row text: "#1 requester" over the map line or install status.
    std::string Format(SongRequest const& request, int position) {
        auto text = fmt::format("<color=#FFD24A>#{}</color> ", position) + UI::Escape(request.requester) + "\n";
        auto detail = request.detail.empty() ? std::string() : " " + UI::Escape(request.detail);
        switch (request.status) {
            case RequestStatus::FetchingInfo:
                // The detail is the lookup's retry note, if BeatSaver failed.
                return text + "<color=#999999><i>loading...</i> · <color=#7FD4FF>" + request.key + "</color>" +
                       (request.detail.empty() ? std::string() : " · " + UI::Escape(request.detail)) + "</color>";
            case RequestStatus::Preparing:
                return text + "<color=#FFD24A>Checking installed map</color>";
            case RequestStatus::Downloading:
                return text + "<color=#FFD24A>Downloading" + detail + "</color>";
            case RequestStatus::Installing:
                text += "<color=#FFD24A>Installing</color>";
                if (!request.detail.empty())
                    text += " <color=#999999>(" + UI::Escape(request.detail) + ")</color>";
                return text;
            case RequestStatus::Selecting:
                return text + "<color=#FFD24A>Selecting" + detail + "</color>";
            default:
                break;
        }

        if (!request.songName.empty())
            text += "<color=#DDDDDD>" + UI::Escape(request.songName) + "</color><color=#999999> · </color>";
        if (!request.songAuthor.empty())
            text += "<color=#999999>" + UI::Escape(request.songAuthor) + " · </color>";
        if (!request.mapper.empty())
            text += "<color=#999999>" + UI::Escape(request.mapper) + " · </color>";
        text += "<color=#7FD4FF>" + request.key + "</color>";
        if (request.status == RequestStatus::NotFound)
            text += " <color=#FF6B6B>[not found]</color>";
        else if (request.status == RequestStatus::Failed || request.status == RequestStatus::Unplayable)
            text += " <color=#FF6B6B>[failed" + detail + "]</color>";
        else if (request.status == RequestStatus::Installed)
            text += request.detail.empty() ? " <color=#7FD4FF>[installed - select]</color>"
                                          : " <color=#FFD24A>[installed: " + UI::Escape(request.detail) + "]</color>";
        else if (!request.detail.empty())
            text += " <color=#FFD24A>[" + UI::Escape(request.detail) + "]</color>";
        return text;
    }
}

namespace StandaloneStreamChat {
    RequestRow* RequestRow::Create(UnityEngine::Transform* parent) {
        auto go = UnityEngine::GameObject::New_ctor("RequestRow");
        auto rect = go->AddComponent<UnityEngine::RectTransform*>();
        rect->SetParent(parent, false);
        rect->set_anchorMin({0.0f, 1.0f});
        rect->set_anchorMax({1.0f, 1.0f});
        rect->set_pivot({0.5f, 1.0f});

        // A faint band; presses on it fall through to the panel's grab surface.
        auto background = AddImage(go, BSML::Utilities::ImageResources::GetWhitePixel(), UnityEngine::Color(1.0f, 1.0f, 1.0f, 0.06f), false);
        background->set_preserveAspect(false);

        auto row = go->AddComponent<RequestRow*>();
        row->_rect = rect;
        row->_background = background;
        row->_requestId = -1;
        row->_status = -1;
        row->_fill = 0.0f;

        auto iconGo = NewChild(rect, "PlatformIcon");
        row->_platformIcon = AddImage(iconGo, nullptr, White, false);

        auto text = BSML::Lite::CreateText(rect, "", TMPro::FontStyles::Normal, 3.4f);
        text->set_alignment(TMPro::TextAlignmentOptions::MidlineLeft);
        SetWordWrap(text, false);
        text->set_overflowMode(TMPro::TextOverflowModes::Ellipsis);
        text->set_richText(true);
        text->set_raycastTarget(false);
        auto label = text->get_rectTransform();
        label->set_anchorMin({0.0f, 0.0f});
        label->set_anchorMax({1.0f, 1.0f});
        row->_text = text;

        // The buttons read the row's current request when pressed.
        UnityW<RequestRow> self(row);
        row->_accept = MakeButton(rect, "Accept", UI::Icons::Accept(), AcceptTint, row->_acceptIcon, [self] {
            if (self)
                Requests::SongRequestManager::Instance().Accept(self->_requestId);
        });
        row->_deny = MakeButton(rect, "Deny", UI::Icons::Deny(), DenyTint, row->_denyIcon, [self] {
            if (self)
                Requests::SongRequestManager::Instance().Deny(self->_requestId);
        });

        auto ringGo = NewChild(rect, "Progress");
        auto ring = AddImage(ringGo, UI::Icons::Ring(), RingTint, false);
        ring->set_type(UnityEngine::UI::Image::Type::Filled);
        ring->set_fillMethod(UnityEngine::UI::Image::FillMethod::Radial360);
        ring->set_fillOrigin(2);  // top
        ring->set_fillClockwise(true);
        ring->set_fillAmount(0.0f);
        row->_progress = ring;
        ringGo->SetActive(false);
        return row;
    }

    void RequestRow::Show(SongRequest const& request, int position, float height, bool canAccept, float fontSize, UnityEngine::Material* textMaterial) {
        _rect->set_sizeDelta({0.0f, height});
        bool busy = Busy(request.status);
        bool showAccept = !busy && request.status != RequestStatus::Unplayable;
        auto platform = UI::Icons::Platform(request.platform);

        // Keep each control inside its row even before the canvas has run a layout pass.
        constexpr float margin = 2.0f, gap = 1.2f;
        float control = std::min(height * 0.55f, 12.0f);
        float ring = std::min(std::max(0.0f, height - 2.0f), 16.0f);
        PlaceSquare(_platformIcon, false, margin, control);
        PlaceSquare(_denyIcon, true, margin, control);
        PlaceSquare(_acceptIcon, true, margin + control + gap, control);
        PlaceSquare(_progress, true, margin, ring);
        float left = margin + (platform ? control + gap : 0.0f);
        float right = margin + (busy ? ring + gap : (showAccept ? 2 : 1) * (control + gap));
        auto label = _text->get_rectTransform();
        label->set_offsetMin({left, 1.0f});
        label->set_offsetMax({-right, -1.0f});

        _platformIcon->set_sprite(platform);
        _platformIcon->get_gameObject()->SetActive(platform != nullptr);

        UnityEngine::Material* current = _text->get_fontSharedMaterial();
        if (textMaterial && current != textMaterial)
            _text->set_fontSharedMaterial(textMaterial);
        _text->set_fontSize(fontSize);
        _text->set_text(Format(request, position));

        _requestId = request.id;
        _status = static_cast<int>(request.status);
        _fill = request.progress;
        _accept->get_gameObject()->SetActive(showAccept);
        _deny->get_gameObject()->SetActive(!busy);
        _progress->get_gameObject()->SetActive(busy);
        SetCanAccept(canAccept);
        SetEnabled(_deny, _denyIcon, DenyTint, !busy);

        if (request.status == RequestStatus::Downloading) {
            _progress->set_fillAmount(std::clamp(std::max(0.04f, _fill), 0.0f, 1.0f));
            _progress->get_transform()->set_localRotation(UnityEngine::Quaternion::get_identity());
        } else if (Spins(_status)) {
            _progress->set_fillAmount(0.72f);
            Animate();
        }
    }

    void RequestRow::SetCanAccept(bool canAccept) { SetEnabled(_accept, _acceptIcon, AcceptTint, canAccept && Acceptable(_status)); }

    void RequestRow::Animate() {
        if (!Spins(_status))
            return;
        _progress->get_transform()->set_localRotation(UnityEngine::Quaternion::Euler(0.0f, 0.0f, -UnityEngine::Time::get_unscaledTime() * 240.0f));
    }
}
