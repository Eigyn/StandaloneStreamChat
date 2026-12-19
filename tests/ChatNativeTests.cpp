// Runs the production clients/loaders/decoder with an in-memory transport.
// No messages or HTTP requests leave this executable.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "Chat/Json.hpp"
#include "Config.hpp"
#define private public
#include "Chat/TwitchIrcClient.hpp"
#include "Chat/YouTubeChatClient.hpp"
#include "Chat/KickChatClient.hpp"
#include "Chat/ThirdPartyEmotes.hpp"
#include "Chat/ChatManager.hpp"
#undef private
#include "Speech/Speech.hpp"
#include "Chat/MessageHistory.hpp"
#include "Chat/MessageMetadata.hpp"
#include "UI/EmoteReferences.hpp"
#include "UI/GifDecoder.hpp"
#include "UI/PanelTexture.hpp"
#include "UI/RichText.hpp"
#include "Net/HttpClient.hpp"
#include "Net/SilenceWatchdog.hpp"
#include "Net/TlsConnection.hpp"
#include "Net/WebSocket.hpp"
#include "Requests/BeatSaver.hpp"
#include "Requests/BsrCommand.hpp"
#include "Requests/RequestPermission.hpp"
#include "Chat/ChatFilter.hpp"
#include "Updates/UpdateCheck.hpp"
#include <cmath>
#include "logging.hpp"
#include "Downloader-under-test.hpp"

namespace Fixture {
using namespace StandaloneStreamChat;
std::string wire;
bool received = false;
bool earlyClose = false;
int kickFrame = 0, pongs = 0;
std::atomic<int> tokenCalls{0}, pongsDuringRefresh{0};
std::atomic<bool> refreshing{false};
std::string imageBytes = "image bytes";
std::string liveUrl;
std::deque<int> pollStatuses;
int chatPages = 0;
std::string youTubeBody;  // replaces the default YouTube poll reply when set
std::atomic<int> ffzStatus{200}, httpCalls{0}, channelCalls{0};
std::vector<Chat::ChatMessage> spoken;  // what ChatManager handed to speech
int retiredGeneration = 0;
void Check(bool condition, char const* reason) {
    if (!condition) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
void Wait(std::function<bool()> ready) {
    for (int i = 0; i < 3000 && !ready(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Check(ready(), "worker did not complete");
}
}
namespace modloader {
#ifdef __ANDROID__
char root[] = "/data/local/tmp/ssc-config-XXXXXX";
#else
char root[] = "/tmp/ssc-config-XXXXXX";
#endif
std::filesystem::path get_external_dir() { return root; }
}
namespace StandaloneStreamChat::Speech {
void OnChat(Chat::ChatMessage const& message, int) { Fixture::spoken.push_back(message); }
void PlatformRetired(Chat::ChatPlatform, int generation) { Fixture::retiredGeneration = generation; }
}
namespace StandaloneStreamChat::Net {
TlsConnection::TlsConnection(std::atomic<bool> const& stopping) : _stopping(stopping) {}
TlsConnection::~TlsConnection() = default;
void TlsConnection::Connect(std::string_view, int) {}
void TlsConnection::SendAll(std::string_view) {}
bool TlsConnection::Receive(std::string& out, int) {
    if (Fixture::received) return false;
    Fixture::received = true; out += Fixture::wire; return true;
}
WebSocket::WebSocket(std::atomic<bool> const& stopping) : _tls(stopping), _stopping(stopping) {}
void WebSocket::Connect(std::string_view, std::vector<std::string> const&) {}
void WebSocket::SendText(std::string_view text) {
    if (text != "{}") return;
    ++Fixture::pongs;
    if (Fixture::refreshing) ++Fixture::pongsDuringRefresh;
}
bool WebSocket::Receive(std::string& frame, int) {
    if (Fixture::earlyClose) return false;
    if (Fixture::kickFrame++ == 0)
        frame = R"({"connect":{"expires":true,"ttl":1}})";
    else if (Fixture::kickFrame == 2) {
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        frame = "{}";
    } else if (Fixture::kickFrame <= 12) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        frame = "{}";
    } else return false;
    _receivedBytes += frame.size();
    return true;
}
HttpClient::HttpClient(std::atomic<bool> const&) {}
HttpClient::~HttpClient() = default;
HttpClient::Response HttpClient::Get(std::string const& url, std::vector<std::string> const&, StopWhen) {
    ++Fixture::httpCalls;
    if (url.find("/live_chat?") != std::string::npos) {
        ++Fixture::chatPages;
        if (url.ends_with("gamerdude99")) return {404, ""};
        if (url.ends_with("scheduled99")) return {200, "<html>chat unavailable</html>"};
        return {200, R"("INNERTUBE_API_KEY":"k","INNERTUBE_CONTEXT_CLIENT_VERSION":"2.0")"
                     R"(<script>var ytInitialData = {"contents":{"liveChatRenderer":{"continuations":[{"invalidationContinuationData":{"continuation":"c0"}}]}}};</script>)"};
    }
    if (url.ends_with("/live")) {
        Fixture::liveUrl = url;
        if (url.ends_with("/@scheduled99/live")) return {404, ""};
        return {200, R"(<link rel="canonical" href="https://www.youtube.com/watch?v=AAAAAAAAAAA">)"};
    }
    if (url.starts_with("fixture:")) return {200, Fixture::imageBytes};
    if (url.find("/room/") != std::string::npos)
        return {Fixture::ffzStatus, R"({"room":{"twitch_id":1234},"sets":{"1":{"emoticons":[{"id":4,"name":"ChannelFfz","urls":{"2":"https://fixture/ffz.png"}}]}}})"};
    if (url.find("/cached/users/twitch/") != std::string::npos) {
        ++Fixture::channelCalls;
        return {200, R"({"channelEmotes":[{"id":"bttv","code":"ChannelBttv","imageType":"gif"}],"sharedEmotes":[]})"};
    }
    if (url.find("/users/twitch/") != std::string::npos) {
        ++Fixture::channelCalls;
        return {200, R"({"emote_set":{"emotes":[{"id":"seven","name":"ChannelSeven","data":{"host":{"url":"//fixture/seven","files":[{"name":"2x.avif"},{"name":"2x.gif"},{"name":"2x.webp"}]}}},)"
                     R"({"id":"still","name":"StillSeven","data":{"host":{"url":"//fixture/still","files":[{"name":"2x.png"},{"name":"2x.webp"}]}}},)"
                     R"({"id":"both","name":"BothSeven","data":{"host":{"url":"//fixture/both","files":[{"name":"2x.png"},{"name":"2x.gif"}]}}}]}})"};
    }
    if (url.find("api.beatsaver.com/maps/id/") != std::string::npos)
        return {200, R"({"id":"1a2b","name":"Fallback","metadata":{"songName":"Song","songAuthorName":"Artist","levelAuthorName":"Mapper","duration":245},)"
                     R"("stats":{"score":0.62},"versions":[{"hash":"0123456789ABCDEF0123456789abcdef01234567","downloadURL":"https://fixture/map.zip",)"
                     R"("createdAt":"2024-01-01T00:00:00Z","diffs":[{"nps":7.5},{"notes":0,"nps":0,"characteristic":"Lightshow"},{"nps":3.4}]}]})"};
    if (url.find("betterttv") != std::string::npos) return {200, "[]"};
    if (url.find("frankerfacez") != std::string::npos) return {200, R"({"sets":{}})"};
    return {200, R"({"emotes":[]})"};
}
HttpClient::Response HttpClient::PostJson(std::string const& url, std::string_view body, std::vector<std::string> const&) {
    ++Fixture::httpCalls;
    if (url.ends_with("/auth/connection")) {
        if (Fixture::earlyClose) return {200, R"({"data":{"token":"fixture"}})"};
        if (++Fixture::tokenCalls == 1) return {200, R"({"data":{"token":"fixture"}})"};
        Fixture::refreshing = true;
        for (int i = 0; i < 100 && !Fixture::pongsDuringRefresh; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        Fixture::refreshing = false;
        return {503, ""};
    }
    if (url.find("youtube") != std::string::npos && !Fixture::pollStatuses.empty()) {
        Fixture::Check(body.find(R"("continuation":"c0")") != body.npos, "retry original continuation");
        auto status = Fixture::pollStatuses.front();
        Fixture::pollStatuses.pop_front();
        if (status == -1) throw std::runtime_error("connection reset");
        if (status == -2) return {200, "{}"};
        if (status) return {status, ""};
    }
    if (url.find("youtube") != std::string::npos && !Fixture::youTubeBody.empty())
        return {200, Fixture::youTubeBody};
    if (url.find("youtube") != std::string::npos)
        return {200, R"({"continuationContents":{"liveChatContinuation":{"continuations":[{"invalidationContinuationData":{"continuation":"next","timeoutMs":1000}}],"actions":[{"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"yt1","authorExternalChannelId":"u1","authorName":{"simpleText":"Alice"},"message":{"runs":[{"text":"hello"}]},"authorBadges":[{"liveChatAuthorBadgeRenderer":{"tooltip":"Member","customThumbnail":{"thumbnails":[{"url":"https://fixture/tiny.png","width":16},{"url":"https://fixture/member.png","width":64}]}}}]}}}},{"removeChatItemAction":{"targetItemId":"yt1"}},{"markChatItemsByAuthorAsDeletedAction":{"externalChannelId":"u2"}}]}}})"};
    return {200, R"({"data":{"badges":[{"setID":"vip","version":"1","imageURL":"https://fixture/vip.png"}],"user":{"id":"1234","broadcastBadges":[{"setID":"subscriber","version":"12","imageURL":"https://fixture/sub.png"}]}}})"};
}
std::string UrlEncode(std::string_view value) { return std::string(value); }
}

namespace {
using namespace StandaloneStreamChat;
using namespace Chat;
using Fixture::Check;
void Moderation() {
    for (auto command : {"@target-msg-id=one :tmi.twitch.tv CLEARMSG #fixture :hello\r\n",
                         "@target-user-id=42 :tmi.twitch.tv CLEARCHAT #fixture :alice\r\n",
                         ":tmi.twitch.tv CLEARCHAT #fixture\r\n"}) {
        std::deque<ChatMessage> history;
        ChatMessage other; other.platform = ChatPlatform::YouTube; other.channelName = "fixture"; other.messageId = "one";
        history.push_back(other);
        other.platform = ChatPlatform::Twitch; other.channelName = "other"; history.push_back(other);
        std::string identity;
        TwitchIrcClient client("fixture", [&](ChatMessage message) {
            if (message.event == ChatEvent::ChannelIdentity) identity = message.channelId;
            else if (message.event == ChatEvent::Message) history.push_back(std::move(message));
            else ApplyModeration(history, message);
        }, [](std::string, bool) {});
        Fixture::wire = "@room-id=1234 :tmi.twitch.tv ROOMSTATE #fixture\r\n@id=one;user-id=42;display-name=Alice;room-id=1234 :alice!a@a PRIVMSG #fixture :hello\r\n" + std::string(command);
        Fixture::received = false; client.ConnectAndRead();
        bool single = std::string_view(command).find("CLEARMSG") != std::string_view::npos;
        Check(identity == "1234" && history.size() == (single ? 3 : 2), "moderation targets and channel/platform scope");
        if (single) Check(history.back().isDeleted && history.back().revision == 1 && history.back().text == "[message deleted]", "single deletion retains marker and invalidates its row");
    }
    std::vector<ChatMessage> messages;
    TwitchIrcClient client("fixture", [&](ChatMessage m) { messages.push_back(std::move(m)); }, [](std::string, bool) {});
    Fixture::wire = "@id=rich;user-id=42;badges=subscriber/12,vip/1;bits=100;msg-id=highlighted-message;display-name=Alice;emotes=25:2-6 :alice!a@a PRIVMSG #fixture :\x01" "ACTION 😀 Kappa @FiXtUrE\x01\r\n";
    Fixture::received = false; client.ConnectAndRead();
    Check(messages.size() == 1, "rich message parsed");
    auto const& m = messages.front();
    Check(m.badges.size() == 2 && m.bits == 100 && m.isHighlighted && m.isMention && m.isAction, "badge/bits/highlight/mention metadata");
    Check(m.segments.size() == 3 && m.segments[1].text == "Kappa" && !m.segments[1].animatedUrl.empty(), "Unicode/action emote indexing and animation URL");
    std::deque<ChatMessage> redacted{m};
    ChatMessage deletion; deletion.platform = ChatPlatform::Twitch; deletion.channelName = "fixture";
    deletion.event = ChatEvent::RemoveMessage; deletion.messageId = "rich";
    Check(ApplyModeration(redacted, deletion) && redacted.front().segments.empty() && redacted.front().bits == 0 &&
          !redacted.front().isMention && !redacted.front().isHighlighted, "deleted markers release old emotes and special-message metadata");
    Check(!ContainsMention("email@fixture.com @fixtureOther", "fixture") && ContainsMention("hey @FIXTURE!", "fixture"), "mention word boundaries");
    Fixture::wire = "@display-name=Other;login=blocked;msg-id=resub;system-msg=Subscribed :tmi.twitch.tv USERNOTICE #fixture\r\n";
    Fixture::received = false; client.ConnectAndRead();
    SetFilters({{"blocked"}, false}, {}, false);
    Check(messages.back().isNotice && CheckFilters(messages.back()) == FilterResult::Block, "USERNOTICE respects the login filter");
    SetFilters({}, {}, false);
    Check(NameColorFor("someviewer") == "#9ACD32", "long names keep their fallback colour without signed overflow");
    std::cout << "PASS Twitch moderation scope, identity, Unicode action emotes, badges, bits and mentions\n";
}
void EarlyTwitchClose() {
    for (auto input : {" #Fixture ", "@Fixture", "https://www.twitch.tv/Fixture/?ref=test", "twitch.tv/fixture"})
        Check(TwitchIrcClient(input, [](ChatMessage) {}, [](std::string, bool) {})._channel == "fixture", "normalize Twitch inputs");
    std::vector<std::string> reports;
    int visible = 0;
    TwitchIrcClient client("fixture", [](ChatMessage) {}, [&](std::string line, bool show) {
        reports.push_back(std::move(line));
        visible += show;
        if (reports.size() == 4) client.RequestStop();
    });
    Fixture::wire.clear();
    Fixture::received = false;
    client.Run();
    Check(reports.back().ends_with("retrying in 2s") && visible == 2, "early Twitch closes back off within one outage");
}
void PanelTextures() {
    using namespace UI::PanelTexture;
    auto make = [](int w, int h, auto colour) {
        Image image{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4)};
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                std::array<uint8_t, 4> c = colour(x, y);
                std::copy(c.begin(), c.end(), image.rgba.begin() + (static_cast<size_t>(y) * w + x) * 4);
            }
        return image;
    };
    auto at = [](Image const& image, int x, int y) {
        auto p = image.rgba.begin() + (static_cast<size_t>(y) * image.width + x) * 4;
        return std::array<int, 4>{p[0], p[1], p[2], p[3]};
    };
    auto red = [&](Image const& i, int x, int y) { auto c = at(i, x, y); return c[0] > 200 && c[2] < 50 && c[3] == 255; };
    auto blue = [&](Image const& i, int x, int y) { auto c = at(i, x, y); return c[2] > 200 && c[0] < 50 && c[3] == 255; };
    auto green = [&](Image const& i, int x, int y) { auto c = at(i, x, y); return c[1] > 200 && c[0] < 50 && c[3] == 255; };
    using Rgba = std::array<uint8_t, 4>;
    // Bottom rows: left half red, right half blue. Top row green. Rows run bottom first.
    auto halves = make(4, 4, [](int x, int y) { return y == 3 ? Rgba{0, 255, 0, 255} : x < 2 ? Rgba{255, 0, 0, 255} : Rgba{0, 0, 255, 255}; });

    auto stretched = Compose(halves, {100, 50, 0, Fit::Stretch, 60});
    Check(stretched.width == 600 && stretched.height == 300, "composed at 6 px per unit");
    Check(red(stretched, 10, 10) && blue(stretched, 590, 10) && green(stretched, 300, 290), "stretch covers the panel with one copy");
    Check(PixelsPerUnit(300, 200) * 300 <= MaxComposeSide + 0.5f, "a large panel stays within the size cap");

    auto rounded = Compose(halves, {100, 50, 5, Fit::Stretch, 60});
    Check(at(rounded, 0, 0)[3] == 0 && at(rounded, 599, 299)[3] == 0, "rounded corners are cut out");
    Check(at(rounded, 0, 150)[3] == 255 && at(rounded, 300, 0)[3] == 255, "edges between the corners stay solid");

    // 25-unit tiles, one centred: tile edges at 12.5, 37.5, 62.5 and 87.5 units.
    auto tiled = Compose(halves, {100, 50, 0, Fit::Tile, 25});
    Check(red(tiled, 105, 120) && blue(tiled, 180, 120) && red(tiled, 255, 120) && blue(tiled, 330, 120), "tile repeats at Size, centred");
    Check(blue(tiled, 36, 120), "a tile cut by the panel edge shows its inner half");

    // Frame: the bottom-left third of the source is red, and stays one size.
    auto corner = make(6, 6, [](int x, int y) { return x < 2 && y < 2 ? Rgba{255, 0, 0, 255} : Rgba{0, 0, 255, 255}; });
    for (float width : {120.0f, 125.0f}) {
        auto framed = Compose(corner, {width, 60, 0, Fit::Frame, 30});
        Check(red(framed, 5, 5) && red(framed, 40, 40) && blue(framed, 240, 150) && blue(framed, framed.width / 2, framed.height / 2),
              "frame keeps the corners at a third of Size");
    }

    // Transparent neighbours must not darken what's drawn next to them.
    auto edge = make(2, 1, [](int x, int) { return x == 0 ? Rgba{255, 255, 255, 255} : Rgba{0, 0, 0, 0}; });
    auto blended = Compose(edge, {100, 50, 0, Fit::Stretch, 60});
    auto mid = at(blended, 300, 150);
    Check(mid[3] > 0 && mid[3] < 255 && mid[0] > 250, "filtering keeps colour at soft edges");

    auto wide = Thumbnail(make(4, 2, [](int, int) { return Rgba{255, 0, 0, 255}; }), 64);
    Check(wide.width == 64 && wide.height == 64 && at(wide, 32, 5)[3] == 0 && red(wide, 32, 32), "thumbnail fits and centres");

    Check(Compose({}, {100, 50, 0, Fit::Stretch, 60}).Empty() && Compose(halves, {0, 50, 0, Fit::Stretch, 60}).Empty(), "empty input composes nothing");
    Check(FitFrom(1) == Fit::Tile && FitFrom(2) == Fit::Frame && FitFrom(7) == Fit::Stretch && FitFrom(-1) == Fit::Stretch, "unknown fit is stretch");

    std::vector<unsigned char> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 2, 0, 0, 0, 1, 0};
    auto size = PngSize(png);
    Check(size && size->first == 512 && size->second == 256, "PNG size from the header");
    png[12] = 'X';
    Check(!PngSize(png), "a PNG must start with an IHDR chunk");
    png[12] = 'I';
    png[1] = 'J';
    Check(!PngSize(png) && !PngSize(std::span<unsigned char const>(png.data(), 10)), "not a PNG");

    // Strength above 1 makes faint pixels more solid, capped at opaque.
    auto faint = make(2, 2, [](int, int) { return Rgba{255, 255, 255, 60}; });
    auto boosted = Compose(faint, {100, 50, 0, Fit::Stretch, 60, 2.5f});
    Check(at(boosted, 300, 150)[3] == 150 && at(Compose(faint, {100, 50, 0, Fit::Stretch, 60, 9.0f}), 300, 150)[3] == 255, "strength boosts alpha");

    // Thumbnails over a backdrop are opaque, with the art blended in.
    auto swatch = Thumbnail(make(4, 2, [](int x, int) { return x < 2 ? Rgba{255, 255, 255, 255} : Rgba{0, 0, 0, 0}; }), 64, std::array<uint8_t, 3>{20, 20, 20});
    Check(at(swatch, 32, 5) == std::array<int, 4>{20, 20, 20, 255} && at(swatch, 8, 32) == std::array<int, 4>{255, 255, 255, 255} &&
              at(swatch, 56, 32) == std::array<int, 4>{20, 20, 20, 255},
          "thumbnail backdrop shows through transparent art");
    auto odd = make(3, 3, [](int x, int y) { return Rgba{255, 255, 255, static_cast<uint8_t>(x == 2 || y == 2 ? 255 : 0)}; });
    Check(at(Thumbnail(odd, 1), 0, 0)[3] == 142, "odd dimensions keep the final row and column");
    auto strong = Compose(halves, {100, 50, 5, Fit::Stretch, 60, 3});
    Check(strong.rgba == rounded.rgba, "strength cannot change the antialiasing of opaque corners");
    auto center = make(9, 9, [](int x, int y) { return x / 3 == 1 && y / 3 == 1 ? Rgba{0, 255, 0, 255} : Rgba{255, 0, 0, 255}; });
    auto small = Compose(center, {70, 30, 0, Fit::Frame, 200});
    Check(green(small, small.width / 2, small.height / 2), "an oversized frame retains its middle");
    Check(DisplayName("zigZag") == "ZigZag" && DisplayName("pattern-grid") == "Pattern Grid", "built-in pattern labels");
    std::cout << "PASS panel textures, tiling, frame, alpha, odd dimensions and previews\n";
}

void ConfigFiles() {
    namespace fs = std::filesystem;
    Check(::mkdtemp(modloader::root) != nullptr, "temporary config directory");
    auto dir = ConfigDirectory();
    auto path = dir / (MOD_ID ".json");
    auto queue = dir / (MOD_ID ".Requests.json");
    auto textures = fs::path(modloader::root) / "Textures";
    fs::create_directories(textures / "folder.png");
    std::string bytes(32, 'x');
    std::ofstream(textures / "z.PNG") << bytes;
    std::ofstream(textures / "A test.png") << bytes;
    std::ofstream(textures / "skip.jpg") << bytes;
    std::ofstream(textures.parent_path() / "outside.png") << bytes;
    std::error_code ec;
    using namespace UI::PanelTexture;
    Check(CustomNames(textures, ec) == std::vector<std::string>{"A test.png", "z.PNG"} && !ec, "scan only PNG files, sorted without case");
    Check(ReadCustom(textures, "z.PNG").size() == bytes.size() && ReadCustom(textures, "../outside.png").empty() &&
              ReadCustom(textures, "skip.jpg").empty(), "read only direct custom PNGs");
    fs::remove(textures / "z.PNG");
    Check(CustomNames(textures, ec).size() == 1 && ReadCustom(textures, "z.PNG").empty(), "removed textures disappear on refresh");
    std::ofstream(textures / "z.PNG") << std::string(40, 'y');
    auto replacement = ReadCustom(textures, "z.PNG");
    Check(replacement.size() == 40 && replacement.front() == 'y', "replacement under the same filename is re-read");
    fs::resize_file(textures / "z.PNG", MaxFileBytes + 1);
    Check(ReadCustom(textures, "z.PNG").empty(), "skip oversized files before allocating");
    for (size_t i = 0; i < MaxCustom; ++i)
        std::ofstream(textures / ("sample " + std::to_string(i) + ".png")) << bytes;
    auto limited = CustomNames(textures, ec);
    Check(!ec && limited.size() == MaxCustom && limited.front() == "A test.png" && limited.back() != "z.PNG", "cap in filename order");
    std::cout << "PASS custom PNG listing, removal, replacement and size limits\n";
    // A legacy path that is a directory can never be copied as a file.
    fs::create_directories(dir / "SimpleBSStreamChat.json");
    fs::create_directory(dir / "SimpleBSStreamChat.Requests.json");
    LoadConfig();
    Check(GetConfig().panelTexture.empty() && GetConfig().panelTextureFit == 1, "existing users start without a texture");
    Check(!GetConfig().hideFilteredWords, "the word list starts readable");
    GetConfig().hideFilteredWords = true;
    GetConfig().panelTexture = "custom:A test.png";
    GetConfig().panelTextureFit = 2;
    GetConfig().panelTextureSize = 45;
    GetConfig().panelTextureOpacity = 1.5f;
    GetConfig().twitchChannel = "newchannel";
    SaveConfig();
    Check(fs::exists(dir / (MOD_ID ".LegacyMigrated")) && WriteFileReplacing(queue, "[]"), "permanent migration failures allow saves");
    GetConfig().panelTexture.clear();
    GetConfig().panelTextureFit = 0;
    GetConfig().panelTextureSize = GetConfig().panelTextureOpacity = 0.0f;
    GetConfig().twitchChannel.clear();
    GetConfig().hideFilteredWords = false;
    LoadConfig();
    Check(GetConfig().hideFilteredWords, "a hidden word list stays hidden after a restart");
    Check(GetConfig().twitchChannel == "newchannel" && fs::exists(queue), "settings and queue survive a later launch");
    Check(GetConfig().panelTexture == "custom:A test.png" && GetConfig().panelTextureFit == 2 &&
              GetConfig().panelTextureSize == 45 && GetConfig().panelTextureOpacity == 1.5f, "texture settings survive a restart");
    std::ofstream(path) << R"({"PanelTextureFit":17,"PanelTextureSize":-3,"PanelTextureOpacity":42})";
    LoadConfig();
    Check(GetConfig().panelTextureFit == 1 && GetConfig().panelTextureSize == 10 && GetConfig().panelTextureOpacity == 3, "clamp texture settings");
    std::ofstream(path) << R"({"FontSize":1e39,"PanelWidth":1,"WhoCanRequest":"2","EnableSongRequests":"false","FilterUsersAllow":1})";
    LoadConfig();
    Check(std::isfinite(GetConfig().fontSize) && GetConfig().panelWidth == 70 && !GetConfig().enableSongRequests &&
              GetConfig().whoCanRequest.Get() == 2 && GetConfig().filterUsersAllow, "clamp invalid sizes and keep restrictive settings");
    for (auto field : {R"("FilterUsers":"bob")", R"("FilterWords":false)", R"("FilterUsers":["abc",42])",
                       R"("FilterWords":["spam"],"FilterWordsAllow":"bad")"}) {
        std::ofstream(path) << R"({"EnableTwitch":true,"EnableYouTube":true,"EnableKick":true,)" << field << "}";
        LoadConfig();
        auto const& config = GetConfig();
        Check(config.filterSettingsInvalid && !config.enableTwitch && !config.enableYouTube && !config.enableKick,
              "malformed filters disable all channels and flag the startup warning");
    }
    // A saved "Speech" object with every key away from its default.
    std::ofstream(path) << R"({"TwitchChannel":"kept","Speech":{"enabled":true,"voice":2,"volume":0.5,"duckMusicPercent":25,"rate":0.75,)"
                           R"("speakName":false,"speakPlatform":true,"prefixOnly":true,"userCooldownSeconds":30,"maxChars":80,)"
                           R"("pauseWithGame":true,"betweenSongsOnly":true,"protectiveMode":false,)"
                           R"("panelX":1.5,"panelY":2.5,"panelZ":3.5,"panelPitch":10.5,"panelYaw":-20.5}})";
    auto loaded = [] {
        auto const& s = GetConfig().speech;
        return s.enabled && s.showBar && s.voice == 2 && s.volume == 0.5f && s.duckMusicPercent == 25 && s.rate == 0.75f && !s.speakName &&
               s.speakPlatform && s.prefixOnly && s.userCooldownSeconds == 30 && s.maxChars == 80 && s.pauseWithGame &&
               s.betweenSongsOnly && !s.protectiveMode && s.panelPose.x == 1.5f && s.panelPose.y == 2.5f && s.panelPose.z == 3.5f &&
               s.panelPose.pitch == 10.5f && s.panelPose.yaw == -20.5f && GetConfig().twitchChannel == "kept";
    };
    GetConfig().speech = {};
    LoadConfig();
    Check(loaded(), "saved speech settings load unchanged");
    SaveConfig();
    GetConfig().speech = {};
    GetConfig().twitchChannel.clear();
    LoadConfig();
    Check(loaded(), "speech settings survive a restart beside the others");
    GetConfig().speech.showBar = false;
    SaveConfig();
    GetConfig().speech = {};
    LoadConfig();
    Check(GetConfig().speech.enabled && !GetConfig().speech.showBar, "a hidden speech bar stays hidden after a restart");
    std::ofstream(path) << R"({"Speech":{"enabled":"true","voice":9,"volume":"loud","rate":99,"maxChars":1.5}})";
    GetConfig().speech = {};
    LoadConfig();
    auto const& speech = GetConfig().speech;
    Check(!speech.enabled && speech.voice == 2 && speech.volume == 1.0f && speech.rate == 2.0f && speech.maxChars == 160,
          "wrong types fall back to defaults and out-of-range values clamp");
    std::ofstream(path) << R"({"Speech":[true]})";
    GetConfig().speech = {};
    LoadConfig();
    Check(!GetConfig().speech.enabled, "a Speech value that isn't an object leaves TTS off");
    fs::remove(path);
    fs::create_directory(path);
    LoadConfig();
    SaveConfig();
    Check(fs::is_directory(path), "an unreadable config path survives later saves");
    fs::remove_all(modloader::root);
    std::cout << "PASS permanent migration failures and invalid filter settings\n";
}
void OtherPlatforms() {
    std::atomic<bool> stop{false}; Net::HttpClient http(stop);
    YouTubeChatClient profile("youtube.com/@Name?x", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
    profile.ResolveLiveVideoId(http);
    Check(Fixture::liveUrl == "https://youtube.com/@Name/live", "YouTube profile without scheme");
    for (auto input : {"youtube.com/@Name/featured/", "https://youtube.com/@Name/streams?view=2", "youtube.com/@Name/videos#more"}) {
        YouTubeChatClient tab(input, std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
        tab.ResolveLiveVideoId(http);
        Check(Fixture::liveUrl == "https://youtube.com/@Name/live", "strip the YouTube channel tab");
    }
    YouTubeChatClient legacy("youtube.com/user/streams", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
    legacy.ResolveLiveVideoId(http);
    Check(Fixture::liveUrl == "https://youtube.com/user/streams/live", "preserve a channel named after a tab");
    for (auto input : {"https://www.twitch.tv/popout/NAME/chat?popout=", "dashboard.twitch.tv/u/Name/stream-manager",
                       "https://twitch.tv/u/NAME", "twitch.tv/Name/videos"})
        Check(TwitchLogin(input) == "name", "Twitch pop-out or dashboard resolves the channel");
    for (auto input : {"kick.com/popout/NAME/chat", "https://kick.com/u/Name/studio", "dashboard.kick.com/u/Name"}) {
        KickChatClient channel(input, [](ChatMessage) {}, [](std::string, bool) {});
        Check(channel._channel == "name", "Kick pop-out or dashboard resolves the channel");
    }
    std::string scheduledStatus;
    YouTubeChatClient scheduled("scheduled99", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [&](std::string status, bool) {
        scheduledStatus = status;
        scheduled.RequestStop();
    });
    scheduled.Run();
    Check(scheduledStatus == "YouTube: live chat unavailable - retrying in 5s", "failed handle probe keeps scheduled video retry");
    KickChatClient slug("www.kick.com/Name?x", [](ChatMessage) {}, [](std::string, bool) {});
    Check(slug._channel == "name", "Kick profile without scheme");
    for (std::string input : {"gamerdude99", "AAAAAAAAAAA", "https://youtu.be/gamerdude99"}) {
        Fixture::liveUrl.clear();
        std::string video;
        YouTubeChatClient trial(input, std::make_shared<RecentIds>(20), [&](ChatMessage m) {
            video = m.channelId;
            trial.RequestStop();
        }, [&](std::string status, bool) {
            if (!status.starts_with("YouTube: connected")) trial.RequestStop();
        });
        trial.Run();
        Check((input == "gamerdude99" ? Fixture::liveUrl.ends_with("/@gamerdude99/live") : Fixture::liveUrl.empty()) &&
                  (input.starts_with("https:") ? video.empty() : video == "AAAAAAAAAAA"), "only ambiguous bare IDs fall back to handles");
    }
    Fixture::earlyClose = true;
    std::vector<std::string> closes;
    KickChatClient early("123", [](ChatMessage) {}, [&](std::string status, bool) {
        if (status.starts_with("Kick: disconnected")) closes.push_back(status);
        if (closes.size() == 2 || status.starts_with("Kick: connection lost")) early.RequestStop();
    });
    early.Run();
    Fixture::earlyClose = false;
    Check(closes.size() == 2 && closes.back().ends_with("in 4s"), "Kick backs off on clean closes before subscribing");
    for (int failure : {503, -1, -2, 200}) {
        bool recover = failure != 200;
        Fixture::chatPages = 0;
        Fixture::pollStatuses = {failure, 429, recover ? 0 : 200};
        int connected = 0, problems = 0;
        YouTubeChatClient retry("AAAAAAAAAAA", std::make_shared<RecentIds>(20), [&](ChatMessage) { retry.RequestStop(); },
            [&](std::string status, bool) {
                if (status.starts_with("YouTube: connected")) {
                    ++connected;
                    Check(Fixture::pollStatuses.empty(), "no premature connected notice");
                } else {
                    ++problems;
                    retry.RequestStop();
                }
            });
        retry.Run();
        Check(Fixture::chatPages == 1 && Fixture::pollStatuses.empty() && connected == recover && problems == !recover,
              "transient polls retry in place with a bounded budget");
        Fixture::pollStatuses.clear();
    }
    YouTubeChatClient youtube("@fixture", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
    youtube.RecordViewers(0, 12);
    youtube.RecordViewers(0, std::nullopt);
    youtube.RecordViewers(0, std::nullopt);
    Check(youtube.Viewers() == 12, "short viewer outages keep the count");
    youtube.RecordViewers(0, 15);
    youtube.RecordViewers(1, std::nullopt);
    youtube.RecordViewers(0, std::nullopt);
    youtube.RecordViewers(0, std::nullopt);
    Check(youtube.Viewers() == 15, "success resets failures and other sessions cannot count");
    youtube.RecordViewers(0, std::nullopt);
    Check(youtube.Viewers() == -1, "stale viewer count expires");
    youtube.RecordViewers(0, 0);
    Check(youtube.Viewers() == 0, "viewer counts recover including zero");
    auto result = youtube.Poll(http);
    Check(result.valid && result.messages.size() == 3, "YouTube ordered message/delete/user-purge actions");
    Check(result.messages[0].messageId == "yt1" && result.messages[0].userId == "u1" && result.messages[0].badges[0].imageUrl == "https://fixture/member.png", "YouTube identity and member badge");
    Check(result.messages[1].event == ChatEvent::RemoveMessage && result.messages[1].messageId == "yt1" && result.messages[2].userId == "u2", "YouTube deletion targets");
    Fixture::youTubeBody = R"({"continuationContents":{"liveChatContinuation":{"actions":[{"addChatItemAction":{"item":{"liveChatPaidMessageRenderer":)"
                           R"({"id":"paid","purchaseAmountText":{"simpleText":"$5.00"},"message":{"runs":[{"text":"!bsr 1a2b"}]}}}}}]}}})";
    auto paid = youtube.Poll(http);
    Check(paid.messages.size() == 1 && Requests::ParseBsr(paid.messages[0].text).key == "1a2b" &&
              paid.messages[0].segments.size() == 2 && paid.messages[0].segments.front().text == "* $5.00 ", "Super Chat command and displayed amount");
    SetFilters({}, {}, true);
    Check(CheckFilters(paid.messages.front()) == FilterResult::Show, "paid YouTube commands remain visible");
    auto ordinary = paid.messages.front();
    ordinary.isHighlighted = false;
    Check(CheckFilters(ordinary) == FilterResult::HideCommand, "ordinary commands are still hidden");
    SetFilters({}, {{"bsr"}, false}, true);
    Check(CheckFilters(paid.messages.front()) == FilterResult::Block, "paid commands still respect the blocklist");
    SetFilters({}, {}, false);
    // A new session's first poll replays chat sent before the client started; only newer lines show.
    Fixture::youTubeBody = R"({"continuationContents":{"liveChatContinuation":{"continuations":[{"invalidationContinuationData":{"continuation":"next","timeoutMs":1000}}],"actions":[)"
                           R"({"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"old","timestampUsec":"1000","authorName":{"simpleText":"Bob"},"message":{"runs":[{"text":"before"}]}}}}},)"
                           R"({"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"new","timestampUsec":"9000","authorName":{"simpleText":"Bob"},"message":{"runs":[{"text":"after"}]}}}}}]}}})";
    YouTubeChatClient late("@fixture", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
    late._startedUsec = 5000;
    auto backlog = late.Poll(http);
    Check(backlog.valid && backlog.messages.size() == 1 && backlog.messages[0].messageId == "new", "YouTube skips chat sent before it started");
    Check(late.Poll(http).messages.empty(), "skipped YouTube backlog stays seen");
    Fixture::youTubeBody = R"({"continuationContents":{"liveChatContinuation":{"actions":[)"
                           R"({"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"v","message":{"runs":[{"text":"hey @fixture!"}]}}}}},)"
                           R"({"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"o","authorName":{"simpleText":"@fixture"},"authorBadges":[{"liveChatAuthorBadgeRenderer":{"icon":{"iconType":"OWNER"}}}],"message":{"runs":[{"text":"hello"}]}}}}}]}}})";
    for (auto input : {"https://www.youtube.com/@Fixture/live?x", "UCabcdefghijklmnopqrstuv", "abcdefghijk"}) {
        YouTubeChatClient channel(input, std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
        auto batch = channel.Poll(http);
        Check(batch.messages.size() == 2 && batch.messages.front().isMention, "YouTube channel link or owner handle identifies mentions");
    }
    YouTubeChatClient linked("https://www.youtube.com/@Fixture/live?x", std::make_shared<RecentIds>(20), [](ChatMessage) {}, [](std::string, bool) {});
    Fixture::youTubeBody = R"({"continuationContents":{"liveChatContinuation":{"actions":[{"addChatItemAction":{"item":{"liveChatTextMessageRenderer":{"id":"link","message":{"runs":[{"text":"@fixture!"}]}}}}}]}}})";
    auto linkBatch = linked.Poll(http);
    Check(linkBatch.messages.size() == 1 && linkBatch.messages[0].isMention, "handle link works before the owner chats");
    Fixture::youTubeBody.clear();
    std::deque<ChatMessage> history;
    KickChatClient kick("fixture", [&](ChatMessage m) { if (m.event == ChatEvent::Message) history.push_back(std::move(m)); else ApplyModeration(history, m); }, [](std::string, bool) {});
    try { kick.ReadChat(http, {"42", "1234", "fixture"}); }
    catch (std::exception const&) { Check(false, "a failed refresh must not drop a valid Kick session"); }
    Check(Fixture::tokenCalls == 2 && Fixture::pongs == 11, "Kick keeps handling pings after a failed token refresh");
    Check(Fixture::pongsDuringRefresh > 0, "Kick answers pings while a token request is outstanding");
    kick._chatroomId = "1234";
    rapidjson::Document message;
    message.Parse(R"({"id":"k1","content":"hello @fixture [emote:1:Hi]","sender":{"id":42,"username":"Alice","identity":{"badges_v2":[{"badge_type":"subscriber","name":"Subscriber","image_url":"https://fixture/kick.png","selected":true},{"badge_type":"moderator","selected":false}]}}})");
    kick.HandleChatMessage(&message);
    Check(history.size() == 1 && history[0].userId == "42" && history[0].isMention && history[0].badges.size() == 1 && !history[0].segments.back().animatedUrl.empty(), "Kick badges and GIF metadata");
    Check(history.front().isModerator, "Kick v2 role is available even when its badge is hidden");
    rapidjson::Document deletion; deletion.Parse(R"({"id":"action-id","message":{"id":"k1"}})");
    kick.HandleControl("App\\Events\\MessageDeletedEvent", &deletion);
    Check(history.size() == 1 && history.front().isDeleted, "Kick deletion uses message.id, not action id");
    rapidjson::Document founder;
    founder.Parse(R"({"id":"k2","content":"hi","sender":{"id":43,"username":"Bob","identity":{"badges_v2":[{"badge_type":"kick_founder22","name":"Founder","image_url":"https://ext.cdn.kick.com/chat/badges/founder.png","selected":true}]}}})");
    kick.HandleChatMessage(&founder);
    Check(history.size() == 2 && history[1].badges.size() == 1 &&
              history[1].badges[0].imageUrl == "https://ext.cdn.kick.com/chat/badges/founder.png?width=128",
          "Kick badge images are requested at badge size");
    bool mentioned = false;
    KickChatClient room("chatroom:42", [&](ChatMessage m) { mentioned = m.isMention; }, [](std::string, bool) {});
    rapidjson::Document owner;
    owner.Parse(R"({"id":"own","content":"hey","sender":{"username":"Fixture","identity":{"badges":[{"type":"broadcaster"}]}}})");
    room.HandleChatMessage(&owner);
    room.HandleChatMessage(&message);
    Check(mentioned, "numeric Kick rooms use the broadcaster's name for mentions");
    std::cout << "PASS YouTube ordered removal actions and Kick badges/deletion\n";
}
void Resources() {
    ThirdPartyEmotes loader;
    for (int status : {200, 404, 503}) {
        ThirdPartyEmotes::Cache cache; cache.login = "fixture";
        Fixture::ffzStatus = status; Fixture::channelCalls = 0;
        loader.Load(cache, true, true);
        auto emotes = ThirdPartyEmotes::Merge(cache);
        Check(Fixture::channelCalls == 2 && emotes->contains("ChannelBttv") && emotes->contains("ChannelSeven"), "FFZ failure must not suppress BTTV/7TV");
        auto const& gifOnly = emotes->at("ChannelSeven");
        auto const& stillOnly = emotes->at("StillSeven");
        auto const& both = emotes->at("BothSeven");
        Check(gifOnly.url == "https://fixture/seven/2x.gif" && gifOnly.animatedUrl == gifOnly.url, "7TV emote without a PNG uses its GIF's first frame as the still");
        Check(stillOnly.url == "https://fixture/still/2x.png" && stillOnly.animatedUrl.empty(), "static 7TV emote uses its PNG");
        Check(both.url == "https://fixture/both/2x.png" && both.animatedUrl == "https://fixture/both/2x.gif", "7TV emote with both keeps the PNG still");
        Check(cache.badges->contains("subscriber/12") && cache.badges->contains("vip/1"), "global and channel badge resources");
    }
    Fixture::ffzStatus = 503;
    auto idle = [&] { std::lock_guard lock(loader._lock); return !loader._loading; };
    loader.EnsureLoaded("fixture", true);
    Fixture::Wait(idle);
    auto calls = Fixture::httpCalls.load();
    for (int i = 0; i < 100; i++) loader.EnsureLoaded("fixture", true);
    Check(Fixture::httpCalls == calls, "backoff prevents a retry per frame");
    Fixture::ffzStatus = 200;
    { std::lock_guard lock(loader._lock); loader._nextAttempt = {}; }
    auto version = loader.Version();
    loader.EnsureLoaded("fixture", true);
    Fixture::Wait(idle);
    Check(loader.Snapshot()->contains("ChannelFfz") && Fixture::httpCalls == calls + 1, "retry recovers only failed provider");
    Check(loader.Version() != version, "a changed emote set bumps the version");
    // The scheduled refresh reloads every provider; the same sets must not redraw every row.
    { std::lock_guard lock(loader._lock); loader._nextAttempt = {}; }
    version = loader.Version();
    auto snapshot = loader.Snapshot();
    auto badges = loader.Badges();
    calls = Fixture::httpCalls.load();
    loader.EnsureLoaded("fixture", true);
    Fixture::Wait(idle);
    Check(Fixture::httpCalls > calls + 1 && loader.Version() == version && loader.Snapshot() == snapshot && loader.Badges() == badges,
          "an unchanged full refresh keeps the version and the published sets");
    Fixture::ffzStatus = 503;
    { std::lock_guard lock(loader._lock); loader._nextAttempt = {}; }
    loader.EnsureLoaded("fixture", true);
    Fixture::Wait(idle);
    Check(loader.Snapshot()->contains("ChannelFfz"), "refresh failure preserves previously loaded emotes");
    Check(loader.Version() == version, "a failed refresh that keeps the old sets keeps the version");
    std::cout << "PASS independent provider lookup, retry/backoff, retained resources, channel badges and change-only versions\n";
}
struct Gif {
    std::vector<uint8_t> data;
    size_t widthOffset = 0;
    void U16(int n) { data.push_back(n & 255); data.push_back((n >> 8) & 255); }
    Gif(int w, int h) {
        for (char c : std::string("GIF89a")) data.push_back(c);
        U16(w); U16(h);
        for (int n : {0x81,3,0, 255,0,0, 0,255,0, 0,0,255, 0,0,0}) data.push_back(n);
    }
    void Frame(int left, int top, int w, int h, std::vector<uint8_t> const& pixels, int disposal = 1, bool interlaced = false) {
        for (int n : {0x21,0xF9,4,(disposal << 2) | 1,10,0,3,0,0x2C}) data.push_back(n);
        U16(left); U16(top); widthOffset = data.size(); U16(w); U16(h); data.push_back(interlaced ? 0x40 : 0); data.push_back(2);
        std::vector<uint8_t> packed; unsigned bits = 0, used = 0;
        auto code = [&](unsigned value) { bits |= value << used; used += 3; while (used >= 8) { packed.push_back(bits & 255); bits >>= 8; used -= 8; } };
        for (auto value : pixels) { code(4); code(value); } code(5); if (used) packed.push_back(bits & 255);
        for (size_t start = 0; start < packed.size();) {
            auto count = std::min<size_t>(255, packed.size() - start); data.push_back(count);
            data.insert(data.end(), packed.begin() + start, packed.begin() + start + count); start += count;
        }
        data.push_back(0);
    }
    std::vector<uint8_t> End() { auto bytes = data; bytes.push_back(0x3B); return bytes; }
};
void GifAndReferences() {
    UI::EmoteReferences refs;
    refs.Begin(1); Check(refs.Use("shared"), "reference insert"); refs.End();
    refs.Begin(2); refs.Use("shared"); refs.Use("other"); refs.End();
    std::vector<uint64_t> rows{1}; refs.Retain(rows);
    Check(refs.Contains("shared") && !refs.Contains("other"), "recycling preserves shared image references");
    refs.Begin(3); for (int i = 0; i < 32; i++) Check(refs.Use(std::to_string(i)), "row reference budget");
    Check(!refs.Use("excess"), "over-budget row uses text fallback"); refs.End(); refs.Retain({});
    Check(!refs.Contains("shared"), "hidden rows release pins");
    Gif gif(3, 1); gif.Frame(0,0,3,1,{0,0,0}); gif.Frame(1,0,1,1,{1},2); gif.Frame(2,0,1,1,{2},3); gif.Frame(0,0,1,1,{1});
    UI::GifAnimation animation;
    Check(UI::DecodeGifAnimation(gif.End(), animation) && animation.frames.size() == 4, "GIF multi-frame decode");
    Check(animation.frames[1].rgba[5] == 255 && animation.frames[2].rgba[7] == 0 && animation.frames[2].rgba[10] == 255, "GIF disposal to background/transparency");
    Check(animation.frames[3].rgba[1] == 255 && animation.frames[3].rgba[7] == 0 && animation.frames[3].rgba[8] == 255, "GIF restore-to-previous disposal");
    Check(animation.frames[0].durationMs == 100, "GIF playback rate bound");
    Gif interlaced(1,5); interlaced.Frame(0,0,1,5,{0,1,2,1,0},1,true);
    Check(UI::DecodeGifAnimation(interlaced.End(), animation) && animation.frames[0].rgba[1] == 255 && animation.frames[0].rgba[16] == 255, "GIF interlace and bottom-up rows");
    Gif many(64,64); for (int i = 0; i < 128; i++) many.Frame(0,0,64,64,std::vector<uint8_t>(4096,i%3));
    Check(UI::DecodeGifAnimation(many.End(), animation) && animation.frames.size() == UI::MaxAnimationFrames && animation.Bytes() == UI::MaxAnimationBytes, "GIF frame memory boundary");
    many.Frame(0,0,64,64,std::vector<uint8_t>(4096,0));
    Check(UI::DecodeGifAnimation(many.End(), animation) && animation.frames.size() > 1 && animation.frames.size() <= UI::MaxAnimationFrames && animation.Bytes() <= UI::MaxAnimationBytes, "GIF sampling stays in frame/RAM budget");
    Gif longClip(1,1);
    for (int i = 0; i < 1025; i++) longClip.Frame(0,0,1,1,{static_cast<uint8_t>(i%3)});
    Check(UI::DecodeGifAnimation(longClip.End(), animation) && animation.frames.size() == 1, "GIF over-work-budget static fallback");
    Gif wide(513,1); wide.Frame(0,0,1,1,{0}); Check(!UI::DecodeGifAnimation(wide.End(), animation), "animated source dimension bound");
    Gif invalid(1,1); invalid.Frame(0,0,1,1,{0}); invalid.data[invalid.widthOffset] = 255; invalid.data[invalid.widthOffset + 1] = 255;
    int width, height; std::vector<uint8_t> rgba;
    Check(!UI::DecodeGifFirstFrame(invalid.End(), width, height, rgba), "malformed GIF frame cannot allocate oversized indices");
    std::cout << "PASS active-row pins, GIF compositing/interlace, frame/RAM/rate limits and malformed input\n";
}
void Backpressure() {
    Fixture::httpCalls = 0;
    {
    UI::EmoteDownloader downloader;
    int accepted = 0;
    for (int i = 0; i < 1000; i++) accepted += downloader.Request(std::to_string(i), "fixture:image", "fixture:image", false);
    Fixture::Wait([] { return Fixture::httpCalls > 0; });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Check(accepted <= 65 && Fixture::httpCalls == 1, "bounded jobs and one-result download backpressure");
    UI::EmoteDownloader::Result result; Check(downloader.Take(result), "take completed image");
    Fixture::Wait([] { return Fixture::httpCalls == 2; });
    }
    Gif gif(3,1); gif.Frame(0,0,3,1,{0,0,0}); gif.Frame(0,0,3,1,{1,1,1});
    auto bytes = gif.End(); Fixture::imageBytes.assign(bytes.begin(), bytes.end());
    UI::EmoteDownloader animated;
    animated.SetAnimations(true);
    Check(animated.Request("gif", "fixture:gif", "fixture:gif", true), "animated request queued");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    animated.SetAnimations(false);
    UI::EmoteDownloader::Result still;
    bool taken = false;
    for (int i = 0; i < 3000 && !taken; i++) { taken = animated.Take(still); if (!taken) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    Check(taken && still.animation.frames.empty() && !still.rgba.empty(), "disabling animation frees completed/in-flight frame sets");
    std::cout << "PASS 1,000-image burst stays bounded while the consumer is paused\n";
}
void OversizedImages() {
    // A big animated Kick emote: its first frame, then more data past the download cap.
    Gif gif(2,1); gif.Frame(0,0,2,1,{0,1});
    auto bytes = gif.End(); bytes.resize(UI::MaxDownloadBytes + 4096, 0);
    Fixture::imageBytes.assign(bytes.begin(), bytes.end());
    auto take = [](UI::EmoteDownloader& downloader, UI::EmoteDownloader::Result& result) {
        bool taken = false;
        for (int i = 0; i < 3000 && !taken; i++) { taken = downloader.Take(result); if (!taken) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        return taken;
    };
    {
    UI::EmoteDownloader downloader;
    Check(downloader.Request("big", "fixture:big", "fixture:big", false), "oversized GIF queued");
    UI::EmoteDownloader::Result result;
    Check(take(downloader, result) && result.width == 2 && result.height == 1 && result.rgba.size() == 8 && result.bytes.empty(), "oversized GIF keeps its first frame");
    }
    // A cut-off PNG or JPEG can't be decoded, so nothing reaches Unity.
    Fixture::imageBytes.assign(UI::MaxDownloadBytes + 4096, 'x');
    UI::EmoteDownloader downloader;
    Check(downloader.Request("png", "fixture:png", "fixture:png", false), "oversized image queued");
    UI::EmoteDownloader::Result result;
    Check(take(downloader, result) && result.bytes.empty() && result.rgba.empty(), "oversized non-GIF image is dropped");
    std::cout << "PASS oversized GIFs keep their first frame; other oversized images are dropped\n";
}
// TMP's pre-parse tag hash (GetMarkupTagHashCode in TMP 3.0.6 and 4.0): it
// reads from just after a '<' up to '>', '=' or a space, at most 16 chars.
int32_t PreParseHash(std::string_view text) {
    uint32_t hash = 0;
    for (size_t i = 0; i < text.size() && i < 16; i++) {
        auto c = static_cast<unsigned char>(text[i]);
        if (c == '>' || c == '=' || c == ' ') break;
        if (c >= 'a' && c <= 'z') c -= 32;
        hash = ((hash << 5) + hash) ^ c;
    }
    return static_cast<int32_t>(hash);
}
// True when every '<' and '\' in `escaped` is part of one of Escape()'s own
// tokens, so TMP never reads a character the viewer chose right after one.
bool OnlyEscapeTokens(std::string_view escaped) {
    constexpr std::string_view tokens[] = {"<noparse><</noparse>", "<noparse>\\</noparse>"};
    for (size_t i = 0; i < escaped.size();) {
        auto token = std::find_if(std::begin(tokens), std::end(tokens), [&](std::string_view t) { return escaped.substr(i).starts_with(t); });
        if (token != std::end(tokens)) { i += token->size(); continue; }
        auto c = static_cast<unsigned char>(escaped[i]);
        if (c == '<' || c == '\\' || c < 0x20 || c == 0x7F) return false;
        i++;
    }
    return true;
}
void RichTextEscape() {
    using UI::Escape;
    // The hash port matches TMP's own SLASH_NO_PARSE constant.
    Check(PreParseHash("/noparse>") == -294095813, "TMP pre-parse hash port");
    // At the literal '<' inside an escape token, TMP's pre-parse reads "</noparse"; it must not be a tag it acts on.
    int32_t inner = PreParseHash("</noparse>");
    for (auto tag : {"noparse", "/noparse", "br", "cr", "nbsp", "zwsp", "zwj", "shy", "a", "/a", "style", "/style"})
        Check(inner != PreParseHash(tag), "an escaped '<' never pre-parses as a tag");
    for (std::string_view attack : {"</noparse=1><size=300%><color=#FF0000>TEST", "</noparse x><sprite name=\"ssc3\"> <b>Streamer</b>: hi",
                                    "</NOPARSE =><b>bold", "</nopart^><size=300%>collision", "\\u003C/noparse><size=300%>escaped",
                                    "\\U0000003C/noparse>", "</no</NoParse>parse><size=200%>fixture</size>", "<br><br><br>tall",
                                    "<style=\"Title\">styled</style>", "a\\\\b\\nc", "trailing \\", "trailing <"}) {
        Check(OnlyEscapeTokens(Escape(attack)), "viewer text can't start a tag or an escape");
        // Pieces escaped separately and joined (emote words between them) stay safe too.
        Check(OnlyEscapeTokens(Escape(attack.substr(0, attack.size() / 2)) + Escape(attack.substr(attack.size() / 2))), "escaped pieces join safely");
    }
    Check(Escape("</noparse=1><size=300%>TEST") == "<noparse><</noparse>/noparse=1><noparse><</noparse>size=300%>TEST", "'<' is drawn from its own noparse block");
    Check(Escape("\\u003C") == "<noparse>\\</noparse>u003C", "'\\' is drawn from its own noparse block");
    Check(Escape("a\nb\r\tc\x7F" "d\xE2\x80\xA8" "e\xE2\x80\xA9" "f") == "a b  c d e f", "line breaks and control characters become spaces");
    Check(Escape(std::string_view("a\0b", 3)) == "a b", "a NUL can't cut the row short");
    Check(Escape("héllo 😀 &lt; > plain") == "héllo 😀 &lt; > plain", "ordinary text is unchanged");
    std::cout << "PASS rich-text escaping leaves no tag or escape a viewer can start\n";
}
void Watchdog() {
    using Net::SilenceWatchdog;
    using namespace std::chrono_literals;
    auto start = SilenceWatchdog::Clock::time_point{} + 1h;
    SilenceWatchdog twitch(start, 60s, 80s);
    Check(twitch.Poll(start + 59s) == SilenceWatchdog::Action::None, "quiet under a minute is fine");
    Check(twitch.Poll(start + 60s) == SilenceWatchdog::Action::Probe, "a minute of silence sends a probe");
    Check(twitch.Poll(start + 70s) == SilenceWatchdog::Action::None, "one probe per quiet spell");
    twitch.Heard(start + 75s);
    Check(twitch.Poll(start + 100s) == SilenceWatchdog::Action::None, "a reply restarts the clock");
    Check(twitch.Poll(start + 135s) == SilenceWatchdog::Action::Probe, "the next quiet spell probes again");
    Check(twitch.Poll(start + 155s) == SilenceWatchdog::Action::Dead, "an unanswered probe means the connection is dead");
    SilenceWatchdog kick(start, SilenceWatchdog::Clock::duration::zero(), 30s);
    Check(kick.Poll(start + 29s) == SilenceWatchdog::Action::None, "no probes when the server pings");
    Check(kick.Poll(start + 30s) == SilenceWatchdog::Action::Dead, "no connect reply in time");
    kick.Heard(start + 30s);
    kick.SetDeadAfter(35s);
    Check(kick.Poll(start + 64s) == SilenceWatchdog::Action::None && kick.Poll(start + 65s) == SilenceWatchdog::Action::Dead,
          "a missed server ping plus grace means the connection is dead");
    std::cout << "PASS silent connections are probed and then dropped\n";
}
// Server- and viewer-supplied emote data that must not be trusted: Twitch's
// emote ranges and Kick's [emote:id:name] tokens.
// Every check is reported before exiting, with what the client produced.
void EmoteInputBounds() {
    bool failed = false;
    auto expect = [&](bool ok, std::string const& what) {
        std::cout << (ok ? "  ok   " : "  FAIL ") << what << '\n';
        failed |= !ok;
    };
    auto describe = [](ChatMessage const& m) {
        std::string out = "text=\"" + m.text + "\" segments=" + std::to_string(m.segments.size());
        for (auto const& s : m.segments) out += " [" + s.text + (s.IsEmote() ? " -> " + s.emoteUrl : "") + "]";
        return out;
    };
    std::cout << "Twitch emote ranges:\n";
    for (auto [tag, valid] : {std::pair{"25:0-4", true}, std::pair{"25:0-18446744073709551615", false},
                              std::pair{"25:18446744073709551614-18446744073709551615", false}, std::pair{"25:3-1", false},
                              std::pair{"25:0-8", false}, std::pair{"25:-1-4", false}}) {
        std::vector<ChatMessage> messages;
        TwitchIrcClient client("fixture", [&](ChatMessage m) { messages.push_back(std::move(m)); }, [](std::string, bool) {});
        Fixture::wire = std::string("@id=e;display-name=A;emotes=") + tag + " :a!a@a PRIVMSG #fixture :Kappa hi\r\n";
        Fixture::received = false;
        std::string result;
        try {
            client.ConnectAndRead();
            result = messages.empty() ? "no message" : describe(messages.front());
        } catch (std::exception const& ex) {
            result = std::string("threw ") + ex.what();
        }
        bool emote = !messages.empty() && messages.front().segments.size() == 2 && messages.front().segments[0].text == "Kappa";
        bool none = !messages.empty() && messages.front().segments.empty();
        expect(valid ? emote : none, std::string(tag) + ": " + result);
    }
    std::cout << "Kick emote tokens:\n";
    std::vector<ChatMessage> kicked;
    KickChatClient kick("fixture", [&](ChatMessage m) { kicked.push_back(std::move(m)); }, [](std::string, bool) {});
    int id = 100;
    for (auto [content, valid] : {std::pair{"[emote:12345:Ok]", true}, std::pair{"[emote:../../avatar?x=:Hi]", false},
                                  std::pair{"[emote:1/../2:Hi]", false}, std::pair{"[emote::Hi]", false},
                                  std::pair{"[emote:123456789012345678901234567890:Hi]", false}}) {
        rapidjson::Document doc;
        doc.Parse((R"({"id":"k)" + std::to_string(id++) + R"(","content":")" + content + R"(","sender":{"id":1,"username":"A"}})").c_str());
        kicked.clear();
        kick.HandleChatMessage(&doc);
        auto const* m = kicked.empty() ? nullptr : &kicked.front();
        bool emote = m && m->segments.size() == 1 && m->segments[0].IsEmote() && m->segments[0].emoteUrl == "https://files.kick.com/emotes/12345/fullsize";
        bool literal = m && m->segments.empty() && m->text == content;
        expect(valid ? emote : literal, std::string(content) + ": " + (m ? describe(*m) : "no message"));
    }
    Check(!failed, "emote ranges and ids from the network stay in bounds");
    std::cout << "PASS emote ranges and Kick emote ids are validated\n";
}
// A WhoCanRequest typo must not open requests to everyone.
void RequestPermissions() {
    using namespace Requests;
    for (int who : {0, 1, 2, 3, -1, 99}) {
        bool viewer = MayRequest(who, false, false), moderator = MayRequest(who, false, true), broadcaster = MayRequest(who, true, false);
        bool expected = who == 0 ? viewer && moderator && broadcaster : who == 1 ? !viewer && moderator && broadcaster : !viewer && !moderator && broadcaster;
        Check(expected, "WhoCanRequest 0/1/2 as documented; anything else is broadcaster only");
    }
    Check(IsWhoCanRequest(0) && IsWhoCanRequest(2) && !IsWhoCanRequest(3) && !IsWhoCanRequest(-1), "config values outside 0-2 are rejected");
    std::cout << "PASS request permissions fail closed\n";
}
void RequestLimits() {
    using namespace Requests;
    Check(IsWrongSongCommand("!wrongsong") && IsWrongSongCommand("  !OOPS sorry") && !IsWrongSongCommand("!oopsie") && !IsWrongSongCommand("oops"),
          "!wrongsong and !oops only as the command word");
    Check(IsBsrCommand("!bsr 1a2b") && !IsBsrCommand("!bsrx 1a2b") && ParseBsr("!BSR 1A2B").key == "1a2b", "!bsr parsing unchanged");
    std::atomic<bool> stop{false};
    Net::HttpClient http(stop);
    auto lookup = LookUpMap(http, "1a2b");
    auto const& map = lookup.info;
    Check(lookup.outcome == LookupOutcome::Found && map.hash == "0123456789abcdef0123456789abcdef01234567" && map.songName == "Song",
          "BeatSaver lookup still finds the newest version");
    Check(std::abs(map.rating - 0.62f) < 0.001f && map.durationSeconds == 245 && std::abs(map.lowestNps - 3.4f) < 0.001f,
          "BeatSaver rating, length and easiest difficulty's NPS");
    Check(MapFilterReason(map, 0, 0, 0.0f).empty(), "0 turns every map filter off");
    Check(MapFilterReason(map, 70, 0, 0.0f) == "rated 62%, below 70%" && MapFilterReason(map, 60, 0, 0.0f).empty(), "minimum rating");
    Check(MapFilterReason(map, 0, 4, 0.0f) == "4:05 long, over 4 min" && MapFilterReason(map, 0, 5, 0.0f).empty(), "maximum length");
    Check(MapFilterReason(map, 0, 0, 3.0f) == "easiest difficulty 3.4 NPS, over 3.0" && MapFilterReason(map, 0, 0, 3.5f).empty(),
          "maximum NPS checks the easiest difficulty");
    Check(MapFilterReason(map, 0, std::numeric_limits<int>::max(), 0).empty(), "large length limit cannot wrap");
    Check(MapFilterReason(MapInfo{}, 90, 1, 1.0f).empty(), "stats BeatSaver didn't give never reject a map");
    std::cout << "PASS request commands and map filters\n";
}
void ChatFilters() {
    using namespace Chat;
    Check(NormalizeFilterEntry("  @Spam Bot ") == "spam bot" && NormalizeFilterEntry(" @ ").empty(), "entries trim, lowercase and drop @");
    Check(ContainsPhrase("s\u00adp\u200bam", "spam") && ContainsPhrase("sp\u2060a\u200dm", "spam") &&
              ContainsPhrase("spam", "s\ufe0fp\U000e0100am") && !ContainsPhrase("x\u200bspam", "spam"),
          "ignore invisible formatting on both sides without inventing word boundaries");
    Check(ContainsPhrase("You ARE a Spammer!", "spammer") && ContainsPhrase("buy  followers", "buy  followers") && !ContainsPhrase("classic", "ass") &&
              !ContainsPhrase("caf\xc3\xa9", "caf") && ContainsPhrase("so :badEmote: wow", ":bademote:"),
          "words match whole words in any case");
    Check(ContainsPhrase("“spam”…", "spam") && ContainsPhrase("😀spam😀", "spam") &&
              ContainsPhrase("hi😀😀", "😀") && ContainsPhrase("buy   followers", "buy followers") &&
              !ContainsPhrase("猫spam", "spam") && !ContainsPhrase("spam٣", "spam") &&
              ContainsPhrase("spam\xff", "spam"), "Unicode boundaries, spaces and malformed UTF-8");
    Check(NormalizeFilterEntry(" @ ", true).empty() && NormalizeFilterEntry("@\u200b", true).empty(), "reject a lone @ word");
    Check(!ContainsPhrase("cafe\u0301", "cafe") && !ContainsPhrase("ma\u0300", "ma") &&
              ContainsPhrase("cafe\u0301 time", "cafe\u0301") && !ContainsPhrase("cafe\u0301s", "cafe\u0301") &&
              !ContainsPhrase("a\u093e", "a") && !ContainsPhrase("a\u20dd", "a"), "combining marks remain attached to words");
    Check(!ContainsPhrase("🇦🇺🇸🇪", "🇺🇸") && ContainsPhrase("🇦🇺🇺🇸🇸🇪", "🇺🇸") && ContainsPhrase("🇺🇸🇺🇸", "🇺🇸") &&
              !ContainsPhrase("🇺🇸", "🇺") && !ContainsPhrase("🇺🇸", "🇸"), "regional indicators match on flag boundaries");
    Check(NormalizeFilterEntry(" @Everyone ", true) == "@everyone" && !ContainsPhrase("hi everyone", "@everyone") &&
              ContainsPhrase("hi @everyone", "@everyone"), "a word keeps its leading @");
    SetFilters({{"éva"}, false}, {}, false);
    ChatMessage accented; accented.author = "Éva";
    Check(CheckFilters(accented) == FilterResult::Block, "non-ASCII case in a display name");
    SetFilters({{"nightbot", "ytuser"}, false}, {{"badword"}, false}, true);
    ChatMessage message;
    message.platform = ChatPlatform::Twitch;
    message.author = "NightBot";
    message.text = "hello";
    Check(CheckFilters(message) == FilterResult::Block, "blocklisted by display name");
    message.author = "Night Bot";
    message.authorLogin = "nightbot";
    Check(CheckFilters(message) == FilterResult::Block, "blocklisted by login");
    message.authorLogin.clear();
    message.author = "@ytuser";
    Check(CheckFilters(message) == FilterResult::Block, "a YouTube @name matches without the @");
    message.author = "Viewer";
    message.text = "what a BADWORD";
    Check(CheckFilters(message) == FilterResult::Block, "blocklisted word");
    message.text = "  !bsr 1a2b";
    Check(CheckFilters(message) == FilterResult::HideCommand, "commands are hidden, not blocked");
    message.isNotice = true;
    message.text = "!subscribed";
    Check(CheckFilters(message) == FilterResult::Show, "notices are not commands");
    message.isNotice = false;
    message.text = "hello";
    Check(CheckFilters(message) == FilterResult::Show, "everything else shows");

    SetFilters({{"friend"}, true}, {{"hype"}, true}, false);
    message.author = "Friend";
    message.text = "HYPE train";
    Check(CheckFilters(message) == FilterResult::Show, "on both Allowlists");
    message.text = "hello";
    Check(CheckFilters(message) == FilterResult::Hide, "off the word Allowlist: hidden, requests still see it");
    message.author = "Stranger";
    message.text = "hype";
    Check(CheckFilters(message) == FilterResult::Hide, "off the user Allowlist: hidden");
    SetFilters({{}, true}, {{}, true}, false);
    Check(CheckFilters(message) == FilterResult::Show, "an empty Allowlist lets everything through");
    SetFilters({}, {}, false);
    message.text = "!bsr 1a2b";
    Check(CheckFilters(message) == FilterResult::Show, "filters off");
    std::cout << "PASS chat filters\n";
}
// Which messages ChatManager passes to speech, and which it withdraws.
void SpeechRouting() {
    using namespace Chat;
    auto& chat = ChatManager::Instance();
    constexpr auto slot = static_cast<size_t>(ChatPlatform::Twitch);
    int const generation = chat._generations[slot];
    auto send = [&](char const* author, char const* text, char const* id, ChatEvent event = ChatEvent::Message, int from = -1) {
        ChatMessage message;
        message.platform = ChatPlatform::Twitch;
        message.author = author;
        message.text = text;
        message.messageId = id;
        message.event = event;
        chat.AddFromService(std::move(message), slot, from < 0 ? generation : from);
    };
    auto ids = [] {
        std::string result;
        for (auto const& message : Fixture::spoken)
            result += (message.event == ChatEvent::Message ? "" : "-") + message.messageId + " ";
        Fixture::spoken.clear();
        return result;
    };
    SetFilters({{"troll"}, false}, {}, true);
    send("troll", "!tts blocked", "1");
    send("viewer", "!tts read, not shown", "2");
    send("viewer", "hello", "3");
    Check(ids() == "2 3 " && chat.Snapshot().size() == 1, "Blocklisted is never read; Hide Commands still reaches speech");
    SetFilters({{"friend"}, true}, {}, true);
    send("viewer", "!tts stranger", "4");
    send("viewer", "hi", "5");
    send("friend", "!tts friend", "6");
    Check(ids() == "6 ", "off an Allowlist is not read, commands included");
    send("viewer", "", "3", ChatEvent::RemoveMessage);
    Check(ids() == "-3 ", "moderation reaches speech whatever the filters say");
    SetFilters({}, {}, false);
    send("viewer", "old connection", "7", ChatEvent::Message, generation + 1);
    Check(ids().empty(), "a retired service is not read");
    send("viewer", "queued", "8");
    ids();
    SetFilters({{"viewer"}, false}, {}, false);
    chat.ApplyFilters();
    Check(ids() == "-3 -8 " && chat.Snapshot().empty(), "newly filtered messages are withdrawn from speech");
    SetFilters({}, {}, false);
    chat.RestartPlatform(ChatPlatform::Twitch, false);
    Check(Fixture::retiredGeneration > generation, "a reconnect retires the platform's speech");
    std::cout << "PASS speech routing: filters, moderation, reconnects\n";
}
// A long outage posts one problem line, not one per retry.
struct StatusProbe : Chat::ChatService {
    explicit StatusProbe(StatusHandler onStatus) : ChatService([](ChatMessage) {}, std::move(onStatus)) {}
    ~StatusProbe() override { Stop(); }
    void Run() override {}
    std::optional<int> FetchViewers(Net::HttpClient&) override { return std::nullopt; }
    using ChatService::Report;
    using ChatService::StatusKind;
};
void StatusLines() {
    std::vector<std::string> feed, log;
    StatusProbe probe([&](std::string text, bool show) { log.push_back(text); if (show) feed.push_back(text); });
    using Kind = StatusProbe::StatusKind;
    probe.Report(Kind::Progress, "connecting");
    probe.Report(Kind::Connected, "joined");
    probe.Report(Kind::Problem, "lost 1");
    for (int i = 2; i <= 30; i++) {
        probe.Report(Kind::Progress, "connecting");
        probe.Report(Kind::Problem, "lost " + std::to_string(i));
    }
    probe.Report(Kind::Progress, "connecting");
    probe.Report(Kind::Connected, "joined again");
    probe.Report(Kind::Problem, "lost after recovery");
    Check(log.size() == 64, "every status line is still logged");
    Check(feed == std::vector<std::string>{"connecting", "joined", "lost 1", "joined again", "lost after recovery"},
          "an outage shows its first problem and the recovery, not every retry");
    std::cout << "PASS status lines: one per outage in the feed, all in the log\n";
}
void UpdateNotice() {
    using namespace Updates;
    auto newer = [](std::string_view latest, std::string_view current) { return IsNewer(*ParseVersion(latest), *ParseVersion(current)); };
    Check(ParseVersion("v0.10.0") && ParseVersion("0.10.1-2") && ParseVersion("V1.2.3")->numbers == std::array<unsigned, 3>{1, 2, 3}, "release and test versions parse");
    for (auto bad : {"", "v", "0.10", "0.10.x", "0.10.1-", "0.10.1 ", "0.10.1-a b", "0.10.1+1", "<b>1.0.0</b>"})
        Check(!ParseVersion(bad), "anything else is rejected");
    Check(newer("v0.10.1", "0.10.0") && newer("v0.11.0", "0.10.9") && newer("v1.0.0", "0.99.99"), "a higher release is newer");
    Check(newer("v0.10.1", "0.10.1-2"), "a release is newer than its own test builds");
    Check(!newer("v0.10.0", "0.10.1-2") && !newer("v0.10.1", "0.10.1") && !newer("v0.9.4", "0.10.0"), "same or older releases are not");
    Check(newer("0.10.1-10", "0.10.1-9") && !newer("0.10.1-2", "0.10.1-3"), "test builds compare by number");
    Check(ReleaseTag(R"({"tag_name":"v0.10.0","draft":false,"prerelease":false,"assets":[]})") == "v0.10.0", "release tag from GitHub's reply");
    Check(!ReleaseTag(R"({"tag_name":"v0.11.0","prerelease":true})") && !ReleaseTag(R"({"tag_name":"v0.11.0","draft":true})") &&
              !ReleaseTag(R"({"message":"Not Found"})") && !ReleaseTag("<html>rate limited</html>"),
          "drafts, prereleases and error replies give no tag");
    Check(NoticeText("v0.10.1") == "Updated mod version available on Github (v0.10.1). (https://github.com/Eigyn/StandaloneStreamChat/releases/tag/v0.10.1).",
          "update notice wording and release link");
    std::cout << "PASS update notices compare release and test versions\n";
}
}
int main(int argc, char** argv) {
    if (argc == 2) {
        std::ifstream file(argv[1], std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
        StandaloneStreamChat::UI::GifAnimation animation;
        Fixture::Check(StandaloneStreamChat::UI::DecodeGifAnimation(bytes, animation), "real provider GIF decode");
        Fixture::Check(animation.Bytes() <= StandaloneStreamChat::UI::MaxAnimationBytes && animation.frames.size() <= StandaloneStreamChat::UI::MaxAnimationFrames, "real GIF memory/frame limit");
        std::cout << "PASS real GIF: " << animation.width << 'x' << animation.height << ", " << animation.frames.size() << " sampled frames, " << animation.Bytes() << " bytes\n";
        return 0;
    }
    StandaloneStreamChat::GetConfig().showViewerCounts = false;
    EmoteInputBounds(); RequestPermissions(); RequestLimits(); ChatFilters(); SpeechRouting(); StatusLines(); RichTextEscape(); Watchdog(); UpdateNotice();
    Moderation(); EarlyTwitchClose(); OtherPlatforms(); Resources(); GifAndReferences(); Backpressure(); OversizedImages();
    PanelTextures();
    ConfigFiles();
    std::cout << "All chat native tests passed; external network traffic: none.\n";
}
