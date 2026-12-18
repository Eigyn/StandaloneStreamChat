#include "Chat/YouTubeChatClient.hpp"
#include "Chat/Json.hpp"
#include "Chat/MessageMetadata.hpp"
#include "Net/HttpClient.hpp"
#include "logging.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <future>
#include <optional>
#include <stdexcept>

namespace StandaloneStreamChat::Chat {
    namespace {
        constexpr int MinPollDelayMs = 500;
        // YouTube's timeoutMs (10 s for live chat) is the browser's fallback
        // while it waits for push notifications, which this client doesn't get.
        // Polling that slowly delivered messages in late batches; at 1.5 s they
        // arrive about 2 s after being sent, and an empty poll is about 2 KB.
        constexpr int MaxPollDelayMs = 1500;

        std::vector<std::string> const& PageHeaders() {
            // Pre-accepted consent cookies so EU viewers don't get the consent interstitial.
            // Never destroyed: the chat threads may still use it while the mod unloads.
            static auto const& headers = *new std::vector<std::string>{"Accept-Language: en-US,en;q=0.9", "Cookie: CONSENT=YES+cb; SOCS=CAI"};
            return headers;
        }

        bool IsIdChar(unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; }

        bool LooksLikeVideoId(std::string_view value) {
            return value.size() == 11 && std::all_of(value.begin(), value.end(), IsIdChar);
        }

        // A video id typed directly, or one inside a watch, youtu.be or /live/
        // link (pasted into the settings, or /live's canonical link).
        std::string VideoIdFromInput(std::string_view value) {
            if (LooksLikeVideoId(value))
                return std::string(value);
            for (std::string_view marker : {"watch?v=", "&v=", "youtu.be/", "/live/"}) {
                auto at = value.find(marker);
                if (at == std::string_view::npos)
                    continue;
                auto start = at + marker.size();
                auto id = value.substr(start, 11);
                bool ends = start + 11 >= value.size() || !IsIdChar(static_cast<unsigned char>(value[start + 11]));
                if (LooksLikeVideoId(id) && ends)
                    return std::string(id);
            }
            return {};
        }

        // How long a connected session may stay silent before /live is asked
        // again whether it points somewhere else.
        constexpr auto SilentSessionCheck = std::chrono::minutes(2);

        std::string Trim(std::string_view value) {
            auto first = value.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos)
                return {};
            return std::string(value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1));
        }

        std::string MentionName(std::string_view channel) {
            if (!VideoIdFromInput(channel).empty() || (channel.starts_with("UC") && channel.size() == 24))
                return {};
            if (auto handle = channel.find("/@"); handle != channel.npos)
                channel.remove_prefix(handle + 1);
            else if (channel.find('/') != channel.npos)
                return {};
            return std::string(channel.substr(0, channel.find_first_of("/?#")));
        }

        std::string BuildLiveUrl(std::string channel) {
            auto host = channel.substr(0, channel.find('/'));
            std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return std::tolower(c); });
            if (host == "youtube.com" || host == "www.youtube.com" || host == "m.youtube.com")
                channel.insert(0, "https://");
            if (channel.starts_with("http://"))
                channel.replace(0, 7, "https://");
            if (channel.starts_with("https://")) {
                // A pasted channel link: its /live page shows the current stream.
                channel = channel.substr(0, channel.find_first_of("?#"));
                while (!channel.empty() && channel.back() == '/')
                    channel.pop_back();
                // Only remove tabs after a complete channel path. For example,
                // /user/streams names a channel while /@name/streams is a tab.
                auto start = channel.find('/', 8);  // after https://
                auto last = channel.rfind('/');
                if (start < last) {
                    std::string_view path(channel);
                    auto parent = path.substr(start + 1, last - start - 1);
                    auto tab = path.substr(last + 1);
                    if (parent != "channel" && parent != "user" && parent != "c") {
                        for (std::string_view name : {"featured", "streams", "videos", "shorts", "playlists", "community", "posts",
                                                      "channels", "about", "store", "podcasts", "releases", "search", "courses"}) {
                            if (tab == name) {
                                channel.resize(last);
                                break;
                            }
                        }
                    }
                }
                if (!channel.ends_with("/live"))
                    channel += "/live";
                return channel;
            }
            if (channel.size() == 24 && channel.starts_with("UC") && std::all_of(channel.begin(), channel.end(), IsIdChar))
                return "https://www.youtube.com/channel/" + channel + "/live";
            if (!channel.starts_with('@'))
                channel.insert(0, "@");
            return "https://www.youtube.com/" + channel + "/live";
        }

        std::string ExtractBetween(std::string_view text, std::string_view prefix, std::string_view suffix) {
            auto start = text.find(prefix);
            if (start == std::string_view::npos)
                return {};
            start += prefix.size();
            auto end = text.find(suffix, start);
            return end == std::string_view::npos ? std::string() : std::string(text.substr(start, end - start));
        }

        std::string_view ExtractYtInitialData(std::string_view html) {
            for (std::string_view marker : {"window[\"ytInitialData\"] = ", "var ytInitialData = "}) {
                auto start = html.find(marker);
                if (start == std::string_view::npos)
                    continue;
                start += marker.size();
                auto end = html.find(";</script>", start);
                if (end != std::string_view::npos)
                    return html.substr(start, end - start);
            }
            return {};
        }

        constexpr std::string_view ContinuationKinds[] = {"invalidationContinuationData", "timedContinuationData", "reloadContinuationData"};

        std::string FindInitialContinuation(Json::Value const* root) {
            auto renderer = Json::Path(root, {"contents", "liveChatRenderer"});
            if (!renderer)
                return {};

            // Prefer the unfiltered "Live chat" view over the default "Top chat".
            // Localized titles still come in Top chat, Live chat order, so the
            // last submenu continuation is the fallback.
            auto items = Json::Path(renderer, {"header", "liveChatHeaderRenderer", "viewSelector", "sortFilterSubMenuRenderer", "subMenuItems"});
            if (Json::IsArray(items)) {
                std::string last;
                for (auto const& entry : items->GetArray()) {
                    auto continuation = Json::Scalar(Json::Path(&entry, {"continuation", "reloadContinuationData", "continuation"}));
                    if (continuation.empty())
                        continue;
                    auto title = Json::Scalar(Json::Get(&entry, "title"));
                    std::transform(title.begin(), title.end(), title.begin(), [](unsigned char c) { return std::tolower(c); });
                    if (title.find("live") != std::string::npos)
                        return continuation;
                    last = std::move(continuation);
                }
                if (!last.empty())
                    return last;
            }

            auto continuations = Json::Get(renderer, "continuations");
            if (Json::IsArray(continuations) && !continuations->Empty()) {
                auto head = &(*continuations)[0];
                for (auto kind : ContinuationKinds) {
                    auto continuation = Json::Scalar(Json::Path(head, {kind, "continuation"}));
                    if (!continuation.empty())
                        return continuation;
                }
            }
            return {};
        }

        // Text and emoji runs as segments. Custom channel emotes become emote
        // segments (their image, falling back to the :shortcut:); standard emoji
        // stay text, which the Unicode core mod's font already draws.
        std::vector<ChatSegment> RunsToSegments(Json::Value const* runs) {
            std::vector<ChatSegment> segments;
            if (!Json::IsArray(runs))
                return segments;
            for (auto const& run : runs->GetArray()) {
                if (auto part = Json::Get(&run, "text"); part && part->IsString()) {
                    segments.push_back({std::string(part->GetString(), part->GetStringLength())});
                    continue;
                }
                auto emoji = Json::Get(&run, "emoji");
                if (!emoji)
                    continue;
                auto shortcuts = Json::Get(emoji, "shortcuts");
                auto shortcut = Json::IsArray(shortcuts) && !shortcuts->Empty() ? Json::Scalar(&(*shortcuts)[0]) : std::string();
                auto custom = Json::Get(emoji, "isCustomEmoji");
                if (custom && custom->IsBool() && custom->GetBool()) {
                    // Thumbnails are listed smallest first.
                    auto thumbnails = Json::Path(emoji, {"image", "thumbnails"});
                    auto url = Json::IsArray(thumbnails) && !thumbnails->Empty()
                                   ? Json::Scalar(Json::Get(&(*thumbnails)[thumbnails->Size() - 1], "url"))
                                   : std::string();
                    auto name = shortcut.empty() ? std::string(":emote:") : shortcut;
                    auto id = Json::Scalar(Json::Get(emoji, "emojiId"));
                    if (url.empty())
                        segments.push_back({std::move(name)});
                    else
                        segments.push_back({std::move(name), "yt:" + StableKey(id.empty() ? url : id), std::move(url)});
                } else {
                    auto character = Json::Scalar(Json::Get(emoji, "emojiId"));
                    segments.push_back({!character.empty() ? character : shortcut.empty() ? ":emoji:" : shortcut});
                }
            }
            return segments;
        }

        std::string TextOf(std::vector<ChatSegment> const& segments) {
            std::string text;
            for (auto const& segment : segments)
                text += segment.text;
            return text;
        }

        // `cutoffUsec`: messages sent earlier are YouTube's backlog and are
        // skipped (0 keeps everything).
        std::optional<ChatMessage> ParseItem(Json::Value const* item, RecentIds& seen, int64_t cutoffUsec) {
            auto renderer = Json::Get(item, "liveChatTextMessageRenderer");
            std::string paidAmount;
            bool isPaid = false;
            if (!renderer) {
                renderer = Json::Get(item, "liveChatPaidMessageRenderer");
                if (!renderer)
                    return std::nullopt;  // memberships, mode changes, deletions: ignored for now
                isPaid = true;
                paidAmount = Json::Scalar(Json::Path(renderer, {"purchaseAmountText", "simpleText"}));
            }

            ChatMessage chat;
            chat.platform = ChatPlatform::YouTube;
            chat.userId = Json::Scalar(Json::Get(renderer, "authorExternalChannelId"));
            chat.isHighlighted = isPaid;
            chat.author = Json::Scalar(Json::Path(renderer, {"authorName", "simpleText"}));
            if (chat.author.empty())
                chat.author = "unknown";
            chat.segments = RunsToSegments(Json::Path(renderer, {"message", "runs"}));
            chat.text = Trim(TextOf(chat.segments));
            // Keep the payment in the display runs and the original command in text.
            if (isPaid)
                chat.segments.insert(chat.segments.begin(), ChatSegment{Trim("* " + paidAmount) + " "});
            bool anyEmote = std::any_of(chat.segments.begin(), chat.segments.end(), [](ChatSegment const& s) { return s.IsEmote(); });
            if (!anyEmote && !isPaid)
                chat.segments.clear();  // plain text needs no segments

            auto timestamp = Json::Scalar(Json::Get(renderer, "timestampUsec"));
            auto id = Json::Scalar(Json::Get(renderer, "id"));
            if (id.empty() && !timestamp.empty())
                id = "fallback:" + timestamp + ":" + chat.author + ":" + chat.text;
            if (!id.empty() && !seen.Insert(id))
                return std::nullopt;
            // A new session's first poll replays recent chat. Twitch and Kick
            // only show what's sent once connected, so skip the older lines
            // (still remembered as seen above).
            if (cutoffUsec > 0 && !timestamp.empty() && std::strtoll(timestamp.c_str(), nullptr, 10) < cutoffUsec)
                return std::nullopt;
            chat.messageId = id;

            if (auto badges = Json::Get(renderer, "authorBadges"); Json::IsArray(badges)) {
                for (auto const& badge : badges->GetArray()) {
                    auto icon = Json::Scalar(Json::Path(&badge, {"liveChatAuthorBadgeRenderer", "icon", "iconType"}));
                    chat.isBroadcaster |= icon == "OWNER";
                    chat.isModerator |= icon == "MODERATOR";
                    auto badgeRenderer = Json::Get(&badge, "liveChatAuthorBadgeRenderer");
                    auto label = Json::Scalar(Json::Get(badgeRenderer, "tooltip"));
                    auto thumbnails = Json::Path(badgeRenderer, {"customThumbnail", "thumbnails"});
                    auto url = Json::IsArray(thumbnails) && !thumbnails->Empty()
                                   ? Json::Scalar(Json::Get(&(*thumbnails)[thumbnails->Size() - 1], "url"))
                                   : std::string();
                    if (chat.badges.size() < 16)
                        chat.badges.push_back({icon.empty() ? label : icon, "", label.empty() ? icon : label, std::move(url)});
                }
            }
            chat.color = chat.isBroadcaster ? "#FFD600" : chat.isModerator ? "#5E84F1" : NameColorFor(chat.author);
            return chat;
        }
    }

    YouTubeChatClient::YouTubeChatClient(std::string_view channel, std::shared_ptr<RecentIds> seen, MessageHandler onMessage, StatusHandler onStatus)
        : ChatService(std::move(onMessage), std::move(onStatus)), _channel(Trim(channel)), _mentionName(MentionName(_channel)), _seen(std::move(seen)) {}

    YouTubeChatClient::~YouTubeChatClient() { Stop(); }

    void YouTubeChatClient::Run() {
        using namespace std::chrono;
        // Anything sent before now is backlog. Two seconds of slack covers a
        // headset clock running slightly ahead of YouTube's.
        _startedUsec = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() - 2'000'000;
        // /live can lag a stream that has just started, so a channel that
        // isn't live (or whose chat won't load) is checked often at first.
        constexpr int OfflineDelays[] = {15, 30, 60, 120};
        constexpr int BootstrapDelays[] = {5, 15, 30, 60};
        int errorDelaySeconds = 2;
        int offlineChecks = 0;
        int bootstrapFailures = 0;
        bool reportedOffline = false;
        auto fixedVideo = VideoIdFromInput(_channel);
        // Keep the probe across reconnects so discarding an in-flight future
        // cannot block the chat thread. Only consume a ready result.
        std::future<std::string> liveProbe;
        uint64_t session = 0, probeSession = 0;
        while (!_stopping) {
            SetViewerSession({});  // each pass starts a new session
            try {
                Net::HttpClient http(_stopping);
                auto videoId = !fixedVideo.empty() ? fixedVideo : ResolveLiveVideoId(http);
                if (videoId.empty()) {
                    _viewers = -1;
                    // Only say so once per offline stretch.
                    if (!reportedOffline)
                        Report(StatusKind::Connected, fmt::format("YouTube: {} is not live - will connect when it is", _channel));
                    reportedOffline = true;
                    SleepFor(seconds(OfflineDelays[std::min(offlineChecks++, 3)]));
                    continue;
                }
                reportedOffline = false;
                offlineChecks = 0;

                bool ready = Bootstrap(http, videoId);
                // A bare handle can look exactly like a video ID. Keep explicit links pinned.
                if (!ready && !fixedVideo.empty() && LooksLikeVideoId(_channel) && !_stopping) {
                    try {
                        auto live = ResolveLiveVideoId(http);
                        if (!live.empty() && live != videoId && Bootstrap(http, live)) {
                            fixedVideo.clear();
                            _mentionName = _channel;
                            videoId = std::move(live);
                            ready = true;
                        }
                    } catch (std::runtime_error const& ex) {
                        // A scheduled video usually has no matching handle. Keep its chat retry schedule.
                        DEBUG("YouTube: handle fallback failed: {}", ex.what());
                        if (_stopping)
                            break;
                    }
                }
                if (!ready) {
                    int delay = BootstrapDelays[std::min(bootstrapFailures++, 3)];
                    Report(StatusKind::Problem, fmt::format("YouTube: live chat unavailable - retrying in {}s", delay));
                    SleepFor(seconds(delay));
                    continue;
                }
                bootstrapFailures = 0;
                bool connected = false;
                int retries = 0;
                ++session;

                auto lastMessage = steady_clock::now();
                auto nextCheck = lastMessage + SilentSessionCheck;
                while (!_stopping) {
                    auto result = Poll(http);
                    if (result.retryable && retries < 2) {
                        // No actions or new continuation were received. Keep this session.
                        SleepFor(seconds(1 << retries++));
                        continue;
                    }
                    retries = 0;
                    if (result.valid && !connected) {
                        connected = true;
                        SetViewerSession({videoId, _apiKey, _clientVersion});
                        Report(StatusKind::Connected, fmt::format("YouTube: connected to live chat ({})", videoId));
                    }
                    for (auto& message : result.messages) {
                        if (message.event == ChatEvent::Message)
                            lastMessage = steady_clock::now();
                        message.channelId = videoId;
                        message.channelName = _channel;
                        auto count = ++_messageCount;
                        if (count <= 5 || count % 100 == 0)
                            INFO("YouTube: received message #{} (from {})", count, message.author);
                        _onMessage(std::move(message));
                    }
                    if (!result.valid) {
                        SetViewerSession({});
                        Report(StatusKind::Problem, "YouTube: chat ended or reset - reconnecting");
                        SleepFor(seconds(errorDelaySeconds));
                        errorDelaySeconds = std::min(errorDelaySeconds * 2, 120);
                        break;
                    }
                    errorDelaySeconds = 2;
                    auto now = steady_clock::now();
                    bool silent = now - lastMessage >= SilentSessionCheck;
                    if (liveProbe.valid() && liveProbe.wait_for(seconds::zero()) == std::future_status::ready) {
                        try {
                            auto current = liveProbe.get();
                            if (probeSession == session && silent && !current.empty() && current != videoId) {
                                INFO("YouTube: /live now points at {} instead of {}", current, videoId);
                                Report(StatusKind::Progress, "YouTube: found the channel's current stream - reconnecting");
                                break;
                            }
                        } catch (std::exception const& ex) {
                            DEBUG("YouTube: live recheck failed: {}", ex.what());
                        }
                    }
                    // A quiet session can be on a previous or scheduled stream.
                    // Check /live on a separate connection while chat keeps polling.
                    if (fixedVideo.empty() && now >= nextCheck) {
                        nextCheck = now + SilentSessionCheck;
                        if (silent && !liveProbe.valid()) {
                            try {
                                liveProbe = std::async(std::launch::async, [this] {
                                    Net::HttpClient probeHttp(_stopping);
                                    return ResolveLiveVideoId(probeHttp);
                                });
                                probeSession = session;
                            } catch (std::exception const& ex) {
                                DEBUG("YouTube: could not start live recheck: {}", ex.what());
                            }
                        }
                    }
                    SleepFor(milliseconds(std::clamp(result.timeoutMs, MinPollDelayMs, MaxPollDelayMs)));
                }
            } catch (std::exception const& ex) {
                if (_stopping)
                    break;
                SetViewerSession({});
                Report(StatusKind::Problem, fmt::format("YouTube: error ({}), retrying in {}s", ex.what(), errorDelaySeconds));
                SleepFor(std::chrono::seconds(errorDelaySeconds));
                errorDelaySeconds = std::min(errorDelaySeconds * 2, 120);
            }
        }
    }

    std::string YouTubeChatClient::ResolveLiveVideoId(Net::HttpClient& http) {
        // The canonical link says which video /live points at. It sits around
        // 800 KB into a page with no gzip available, so stop reading once it's in.
        constexpr std::string_view canonical = "<link rel=\"canonical\" href=\"";
        size_t scanFrom = 0;
        auto response = http.Get(BuildLiveUrl(_channel), PageHeaders(), [&scanFrom, canonical](std::string_view body) {
            auto at = body.find(canonical, scanFrom);
            if (at == std::string_view::npos) {
                scanFrom = body.size() > canonical.size() ? body.size() - canonical.size() : 0;
                return false;
            }
            scanFrom = at;
            return body.find('"', at + canonical.size()) != std::string_view::npos;
        });
        if (!response.Ok())
            throw std::runtime_error(fmt::format("live page HTTP {}", response.status));

        // No canonical link at all means YouTube served some other page (a
        // consent or bot check, or a new layout), not "offline": treat it as
        // an error, which retries within seconds.
        auto href = ExtractBetween(response.body, canonical, "\"");
        if (href.empty())
            throw std::runtime_error(fmt::format("live page has no canonical link ({} KB)", response.body.size() / 1024));
        DEBUG("YouTube: /live for {} points at {}", _channel, href);
        return VideoIdFromInput(href);  // empty when it's the channel page: not live
    }

    bool YouTubeChatClient::Bootstrap(Net::HttpClient& http, std::string const& videoId) {
        _apiKey.clear();
        _clientVersion.clear();
        _continuation.clear();
        // _seen is deliberately kept: a fresh continuation's first poll replays
        // recent messages, and the shared ids are what filter them out.

        auto response = http.Get("https://www.youtube.com/live_chat?is_popout=1&v=" + videoId, PageHeaders());
        if ((response.status == 404 || response.status == 410) && videoId == _channel)
            return false;
        if (!response.Ok())
            throw std::runtime_error(fmt::format("chat page HTTP {}", response.status));
        auto const& html = response.body;

        _apiKey = ExtractBetween(html, "\"INNERTUBE_API_KEY\":\"", "\"");
        _clientVersion = ExtractBetween(html, "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"", "\"");
        if (_clientVersion.empty())
            _clientVersion = ExtractBetween(html, "\"clientVersion\":\"", "\"");
        auto initialData = ExtractYtInitialData(html);
        if (_apiKey.empty() || _clientVersion.empty() || initialData.empty()) {
            WARNING("YouTube: chat page for {} is missing apiKey={} clientVersion={} initialData={} ({} KB)", videoId, !_apiKey.empty(),
                    !_clientVersion.empty(), !initialData.empty(), html.size() / 1024);
            return false;
        }

        rapidjson::Document doc;
        doc.Parse(initialData.data(), initialData.size());
        if (doc.HasParseError()) {
            WARNING("YouTube: chat page data for {} didn't parse", videoId);
            return false;
        }
        _continuation = FindInitialContinuation(&doc);
        if (_continuation.empty())
            WARNING("YouTube: chat page for {} has no chat continuation (chat off, or not a live chat)", videoId);
        return !_continuation.empty();
    }

    void YouTubeChatClient::SetViewerSession(ViewerSession session) {
        std::lock_guard lock(_viewerSessionLock);
        _viewerSession = std::move(session);
        InvalidateViewers();
    }

    // The watch page's live counter ("9,545 watching now"), from InnerTube's
    // updated_metadata with the chat session's key. No counter means it ended.
    std::optional<int> YouTubeChatClient::FetchViewers(Net::HttpClient& http) {
        ViewerSession session;
        {
            std::lock_guard lock(_viewerSessionLock);
            session = _viewerSession;
        }
        if (session.videoId.empty())
            return -1;  // not live, or between sessions
        auto url = "https://www.youtube.com/youtubei/v1/updated_metadata?key=" + Net::UrlEncode(session.apiKey) + "&prettyPrint=false";
        auto body = fmt::format(R"({{"context":{{"client":{{"clientName":"WEB","clientVersion":{},"hl":"en","gl":"US"}}}},"videoId":{}}})",
                                Json::Quote(session.clientVersion), Json::Quote(session.videoId));
        auto response = http.PostJson(url, body, PageHeaders());
        if (!response.Ok()) {
            DEBUG("YouTube: viewer count HTTP {}", response.status);
            return std::nullopt;
        }
        rapidjson::Document doc;
        doc.Parse(response.body.c_str(), response.body.size());
        auto actions = doc.HasParseError() ? nullptr : Json::Get(&doc, "actions");
        if (Json::IsArray(actions)) {
            for (auto const& action : actions->GetArray()) {
                auto viewCount = Json::Path(&action, {"updateViewershipAction", "viewCount", "videoViewCountRenderer", "viewCount"});
                auto text = Json::Scalar(Json::Get(viewCount, "simpleText"));
                if (auto runs = Json::Get(viewCount, "runs"); text.empty() && Json::IsArray(runs)) {
                    for (auto const& run : runs->GetArray())
                        text += Json::Scalar(Json::Get(&run, "text"));
                }
                std::string digits;
                for (char c : text) {
                    if (c >= '0' && c <= '9')
                        digits.push_back(c);
                }
                if (!digits.empty() && digits.size() < 10)
                    return std::stoi(digits);
            }
        }
        return -1;
    }

    YouTubeChatClient::PollResult YouTubeChatClient::Poll(Net::HttpClient& http) {
        PollResult result;
        auto url = "https://www.youtube.com/youtubei/v1/live_chat/get_live_chat?key=" + Net::UrlEncode(_apiKey) + "&prettyPrint=false";
        auto body = fmt::format(R"({{"context":{{"client":{{"clientName":"WEB","clientVersion":{},"hl":"en","gl":"US"}}}},"continuation":{}}})",
                                Json::Quote(_clientVersion), Json::Quote(_continuation));
        Net::HttpClient::Response response;
        try {
            response = http.PostJson(url, body, PageHeaders());
        } catch (std::runtime_error const& ex) {
            if (_stopping)
                throw;
            DEBUG("YouTube: poll transport error: {}", ex.what());
            result.retryable = true;
            return result;
        }
        if (!response.Ok()) {
            DEBUG("YouTube: poll HTTP {}", response.status);
            result.retryable = response.status == 429 || (response.status >= 500 && response.status < 600);
            return result;
        }

        rapidjson::Document doc;
        doc.Parse(response.body.c_str(), response.body.size());
        if (doc.HasParseError() || (doc.IsObject() && doc.MemberCount() == 0)) {
            result.retryable = true;
            return result;
        }
        auto liveChat = Json::Path(&doc, {"continuationContents", "liveChatContinuation"});
        if (!liveChat || !liveChat->IsObject())
            return result;

        auto continuations = Json::Get(liveChat, "continuations");
        auto head = Json::IsArray(continuations) && !continuations->Empty() ? &(*continuations)[0] : nullptr;
        for (auto kind : ContinuationKinds) {
            auto data = Json::Get(head, kind);
            if (!data)
                continue;
            auto next = Json::Scalar(Json::Get(data, "continuation"));
            if (!next.empty()) {
                _continuation = std::move(next);
                result.valid = true;  // no next continuation means the chat ended or changed shape
            }
            if (auto timeout = Json::Get(data, "timeoutMs"); timeout && timeout->IsInt())
                result.timeoutMs = timeout->GetInt();
            break;
        }

        if (auto actions = Json::Get(liveChat, "actions"); Json::IsArray(actions)) {
            for (auto const& action : actions->GetArray()) {
                auto removal = Json::Get(&action, "removeChatItemAction");
                if (!removal) removal = Json::Get(&action, "markChatItemAsDeletedAction");
                auto userRemoval = Json::Get(&action, "markChatItemsByAuthorAsDeletedAction");
                if (!userRemoval) userRemoval = Json::Get(&action, "removeChatItemByAuthorAction");
                if (removal || userRemoval) {
                    ChatMessage event;
                    event.platform = ChatPlatform::YouTube;
                    event.event = userRemoval ? ChatEvent::RemoveUser : ChatEvent::RemoveMessage;
                    event.messageId = Json::Scalar(Json::Get(removal, "targetItemId"));
                    event.userId = Json::Scalar(Json::Get(userRemoval, "externalChannelId"));
                    result.messages.push_back(std::move(event));
                    continue;
                }
                auto item = Json::Path(&action, {"addChatItemAction", "item"});
                if (auto message = ParseItem(item, *_seen, _startedUsec)) {
                    if (_mentionName.empty() && message->isBroadcaster && message->author != "unknown")
                        _mentionName = message->author;
                    result.messages.push_back(std::move(*message));
                }
            }
        }
        // A later action in the same poll can identify the broadcaster.
        for (auto& message : result.messages)
            if (message.event == ChatEvent::Message)
                message.isMention = ContainsMention(message.text, _mentionName);
        return result;
    }
}
