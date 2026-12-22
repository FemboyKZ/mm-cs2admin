#ifndef _INCLUDE_CS2A_OFFLINE_QUEUE_H_
#define _INCLUDE_CS2A_OFFLINE_QUEUE_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Write-ahead journal for every DB write that must not be lost.
//
// A failed query is not sent again by itself, and a crash loses whatever was still waiting.
// Entries are therefore persisted before they are sent and only dropped once their success callback lands.
class CS2AOfflineQueue
{
public:
	// Persist a write, then send it if the DB is connected.
	// `onWritten` runs once the database has it. It does not survive a restart.
	// `note` does, and LoadFromFile's `restore` rebuilds the callback from it.
	// A full queue drops the write and tells the admins, `onWritten` then never runs.
	void Submit(const std::string &query, std::function<void()> onWritten = nullptr, std::string note = "");

	// Drops the entries whose note `match` picks, like a queued ban its unban made moot.
	// One already sent is dropped if it fails, instead of being sent again after the writes queued behind it.
	void Cancel(const std::function<bool(const std::string &note)> &match);

	// " AND NOT (<bound>)" for each lift not written yet whose note is `prefix` and the SQL bound of the rows it covers.
	std::string NotLifted(const std::string &prefix) const;

	// Re-send entries that are not already in flight.
	// Called periodically from GameFrame and after a (re)connect.
	void ProcessQueue();

	// Persist the journal to disk
	void SaveToFile() const;

	// Load the journal from disk (called on plugin load)
	using RestoreFn = std::function<std::function<void()>(const std::string &note)>;
	void LoadFromFile(const RestoreFn &restore = nullptr);

	// Returns true if there are entries waiting for a success callback
	bool HasItems() const
	{
		return !m_entries.empty();
	}

	static constexpr size_t MAX_QUEUE_SIZE = 500;

private:
	struct Entry
	{
		uint64_t id = 0;
		std::string query;
		std::string note;
		// Failures while the server was up.
		int attempts = 0;
		// Sent and not answered yet.
		bool inFlight = false;
		// Failed and waiting for the probe, still inFlight.
		bool failed = false;
		bool cancelled = false;
		std::function<void()> onWritten;
	};

	void Send(Entry &entry);
	void OnAnswer(uint64_t id, bool written);
	void OnProbe(bool serverUp);

	static constexpr int MAX_ATTEMPTS = 5;

	std::vector<Entry> m_entries;
	uint64_t m_nextId = 1;
	bool m_probing = false;
	// A restore can cancel entries mid-load, and saving then would write the file half read.
	bool m_loading = false;
};

extern CS2AOfflineQueue g_CS2AOfflineQueue;

#endif // _INCLUDE_CS2A_OFFLINE_QUEUE_H_
