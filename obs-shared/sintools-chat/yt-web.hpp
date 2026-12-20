// YouTube live chat read from the public chat page, the way a browser shows it: no Data API calls, so
// it costs none of the daily allowance every Sintools and OBSPETS shares. It can only read. Sending and
// moderating still go through the Data API with the streamer's sign-in.
//
// This is how the YouTube website loads chat (youtubei/v1/live_chat), not a published API. When YouTube
// changes it, reading fails (an "error" state) until this is fixed. The page is read anonymously: no
// sign-in, cookie or key of the streamer's is sent.
//
// It hands back each chat item in the Data API's shape (liveChatMessages: {id, snippet: {type,
// publishedAt, ...Details}, authorDetails: {...}}), so the readers in Sintools (youtube.cpp) and OBSPETS
// (hub.cpp) treat it like what the API sent. Everything here blocks: call it from a worker thread.
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace ytweb {

enum class Live { Yes, No, Failed };

// The channel's live video now. `channel`: the signed-in channel's handle (without the @, any case), or
// its id ("UC...") when it has no handle. Failed: YouTube didn't answer, or the page wasn't what it
// should be (*why says what).
// viewers, started: when it's live, how many watch now (-1: the page didn't say) and when it went
// live (ms since the epoch, 0: the page didn't say), from the same page.
Live find_live(const std::string &channel, std::string *video, std::string *why = nullptr, long long *viewers = nullptr,
	       long long *started = nullptr);

class Chat {
public:
	enum class Got { Items, Ended, Failed };

	// Opens `video`'s chat (every message, not "Top chat"). false: it has no chat (turned off, or not
	// live), or YouTube didn't answer. Message ids are the page's, not the Data API's ("LCC..."): see
	// api_message_id to delete one through the API.
	bool open(const std::string &video, std::string *why = nullptr, const std::atomic<bool> *cancel = nullptr);

	// What's new since the last call, in the Data API's shape (JSON objects). The first call after open
	// also brings the chat's last messages (its backlog), as the Data API does. *wait_ms: how long to
	// wait before the next call.
	Got next(std::vector<std::string> *items, long *wait_ms, std::string *why = nullptr,
		 const std::atomic<bool> *cancel = nullptr);

	const std::string &video() const { return video_; }

private:
	std::string video_, continuation_, version_;
};

// The Data API's id of the page's message `page_id`, among `api_ids` (the ids liveChatMessages.list
// gave: GET /liveChat/messages?liveChatId=..&part=id&maxResults=2000, 5 units), or "" if it isn't
// there. Data API ids ("LCC...") are only ever given back as they are.
std::string api_message_id(const std::vector<std::string> &api_ids, const std::string &page_id);

// "$5.00", "CA$10.00", "€2,50", "PLN 20.00", "¥1,000" -> the amount and its ISO currency ("" unknown)
bool parse_amount(const std::string &text, double *amount, std::string *currency);

} // namespace ytweb
