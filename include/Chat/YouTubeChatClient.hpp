#pragma once

#include "Chat/ChatService.hpp"
#include "Chat/RecentIds.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace StandaloneStreamChat::Net {
    class HttpClient;
}

namespace StandaloneStreamChat::Chat {
    /// YouTube live chat through the public InnerTube endpoint the browser's
    /// popout chat uses: no API key from the user, no login, no quota.
    class YouTubeChatClient : public ChatService {
       public:
        /// `seen` outlives this client so a restart doesn't replay the backlog
        /// YouTube puts in a fresh session's first poll.
        YouTubeChatClient(std::string_view channel, std::shared_ptr<RecentIds> seen, MessageHandler onMessage, StatusHandler onStatus);
        ~YouTubeChatClient() override;

       private:
        struct PollResult {
            bool valid = false;  // received a new continuation
            bool retryable = false;  // transient failure, same continuation still usable
            int timeoutMs = 2000;
            std::vector<ChatMessage> messages;
        };

        void Run() override;
        /// The channel's current live video id, or empty if it isn't live.
        std::string ResolveLiveVideoId(Net::HttpClient& http);
        /// Loads the popout chat page and extracts what polling needs.
        bool Bootstrap(Net::HttpClient& http, std::string const& videoId);
        PollResult Poll(Net::HttpClient& http);
        std::optional<int> FetchViewers(Net::HttpClient& http) override;

        /// What the viewer thread needs from the live chat session; an empty
        /// video id while no session is up.
        struct ViewerSession {
            std::string videoId;
            std::string apiKey;
            std::string clientVersion;
        };
        void SetViewerSession(ViewerSession session);

        std::mutex _viewerSessionLock;
        ViewerSession _viewerSession;  // guarded by _viewerSessionLock
        std::string _channel;  // @handle, UC channel id, video id, or URL
        std::string _mentionName;  // handle, or owner name learned from chat for ID inputs
        std::shared_ptr<RecentIds> _seen;
        std::string _apiKey;
        std::string _clientVersion;
        std::string _continuation;
        int _messageCount = 0;
        // When this client started, in microseconds since the epoch. Messages
        // sent before it are YouTube's backlog and aren't shown, the way
        // Twitch and Kick only show chat from after connecting. 0 shows all.
        int64_t _startedUsec = 0;
    };
}
