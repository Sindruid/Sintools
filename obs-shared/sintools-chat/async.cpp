#include "async.hpp"
#include "util.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QObject>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <thread>

namespace cp {

namespace {

std::atomic<bool> g_stop{false};
std::mutex bridge_mu;       // guards bridge: nothing is queued on it while it's being deleted
QObject *bridge = nullptr;  // (UI thread's)

// A few threads taking work off one queue. They sleep while there's none.
class Workers {
public:
	explicit Workers(int n) : n_(n) {}
	void run(std::function<void()> w)
	{
		{
			std::lock_guard<std::mutex> g(m_);
			if (stop_)
				return;
			q_.push_back(std::move(w));
			// a thread only when there's work for it (none at all while Chat+ is idle)
			if (idle_ == 0 && (int)threads_.size() < n_)
				threads_.emplace_back([this] { loop(); });
		}
		cv_.notify_one();
	}
	void stop()
	{
		{
			std::lock_guard<std::mutex> g(m_);
			stop_ = true;
			q_.clear();
		}
		cv_.notify_all();
	}
	void join()
	{
		for (auto &t : threads_)
			if (t.joinable())
				t.join();
		threads_.clear();
	}

private:
	void loop()
	{
		std::unique_lock<std::mutex> g(m_);
		for (;;) {
			idle_++;
			cv_.wait(g, [this] { return stop_ || !q_.empty(); });
			idle_--;
			if (stop_)
				return;
			auto w = std::move(q_.front());
			q_.pop_front();
			g.unlock();
			try {
				w();
			} catch (...) {
				st::warn("Chat+: a background task failed");
			}
			g.lock();
		}
	}
	const int n_;
	std::mutex m_;
	std::condition_variable cv_;
	std::deque<std::function<void()>> q_;
	std::vector<std::thread> threads_; // (only touched under m_, apart from join after stop)
	int idle_ = 0;
	bool stop_ = false;
};

Workers api_pool(3), img_pool(3);

struct Tracked {
	std::thread t;
	std::shared_ptr<std::atomic<bool>> done;
};
std::mutex track_mu;
std::list<Tracked> tracked;

void reap_finished()
{
	std::lock_guard<std::mutex> g(track_mu);
	for (auto it = tracked.begin(); it != tracked.end();) {
		if (*it->done) {
			if (it->t.joinable())
				it->t.join();
			it = tracked.erase(it);
		} else {
			++it;
		}
	}
}

} // namespace

void async_start()
{
	g_stop = false;
	std::lock_guard<std::mutex> g(bridge_mu);
	if (!bridge)
		bridge = new QObject();
}

void async_stop()
{
	g_stop = true;
	api_pool.stop();
	img_pool.stop();
	std::lock_guard<std::mutex> g(bridge_mu);
	delete bridge; // (also drops what's queued on it)
	bridge = nullptr;
}

void async_join()
{
	api_pool.join();
	img_pool.join();
	// the sockets close their handles when told to stop; their threads end within moments
	auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	for (;;) {
		reap_finished();
		{
			std::lock_guard<std::mutex> g(track_mu);
			if (tracked.empty())
				return;
			if (std::chrono::steady_clock::now() > until) {
				st::warn("Chat+: %zu socket thread(s) still running at exit; waiting for them", tracked.size());
				break;
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	std::lock_guard<std::mutex> g(track_mu);
	for (auto &t : tracked)
		if (t.t.joinable())
			t.t.join();
	tracked.clear();
}

bool stopping()
{
	return g_stop;
}

void post_ui(std::function<void()> fn)
{
	std::lock_guard<std::mutex> g(bridge_mu);
	if (!bridge || g_stop)
		return;
	QMetaObject::invokeMethod(
		bridge,
		[fn = std::move(fn)] {
			if (!g_stop)
				fn();
		},
		Qt::QueuedConnection);
}

void run_bg(Pool pool, std::function<void()> work)
{
	if (g_stop)
		return;
	(pool == Pool::Images ? img_pool : api_pool).run(std::move(work));
}

const std::atomic<bool> *cancel_flag()
{
	return &g_stop;
}

void fetch(const std::string &method, const std::string &url, std::vector<std::string> headers, std::string body,
	   std::function<void(HttpResult)> done, long timeout_s)
{
	run_bg(Pool::Api, [=, headers = std::move(headers), body = std::move(body), done = std::move(done)]() mutable {
		HttpResult r = st::http(method, url, headers, body, timeout_s, &g_stop);
		post_ui([r = std::move(r), done = std::move(done)]() mutable { done(std::move(r)); });
	});
}

void track_thread(std::function<void()> body)
{
	reap_finished();
	auto done = std::make_shared<std::atomic<bool>>(false);
	std::lock_guard<std::mutex> g(track_mu);
	tracked.push_back({std::thread([body = std::move(body), done] {
				   body();
				   *done = true;
			   }),
			   done});
}

} // namespace cp
