#include "offline.h"
#include "utils/log.h"
#include "src/common.h"
#include "src/db/database.h"
#include "src/chat/print.h"
#include "src/utils/replace_file.h"

#include "interfaces/sql_mm/sql_mm.h"
#include <algorithm>
#include <fstream>

CS2AOfflineQueue g_CS2AOfflineQueue;

static const char *kDelimiter = "---END_QUERY---";
// Ahead of an entry's query, when it has a note.
static const std::string kNote = "---NOTE---\t";

static std::string QueuePath()
{
	return CS2A_GamePath("addons/cs2admin/queue.txt");
}

static void ReportLostWrite(const char *phrase, const std::string &query)
{
	MMU_LOG_ERROR("Database write lost: %s\n", query.c_str());
	CS2A_ChatToAdminsT(phrase);
}

void CS2AOfflineQueue::Submit(const std::string &query, std::function<void()> onWritten, std::string note)
{
	if (m_entries.size() >= kMaxQueueSize)
	{
		ReportLostWrite("The database queue is full and a write was lost. A ban or block it held lasts only until the server restarts, check the "
						"server log.\n",
						query);
		return;
	}

	Entry entry;
	entry.id = m_nextId++;
	entry.query = query;
	entry.onWritten = std::move(onWritten);
	std::replace(note.begin(), note.end(), '\n', ' ');
	std::replace(note.begin(), note.end(), '\r', ' ');
	entry.note = std::move(note);
	m_entries.push_back(std::move(entry));

	// On disk before it goes out, so a crash or a silent query failure cannot lose it.
	SaveToFile();

	if (g_CS2ADatabase.IsConnected())
	{
		Send(m_entries.back());
	}
	else
	{
		MMU_LOG_INFO("Query queued offline (%zu in queue).\n", m_entries.size());
	}
}

void CS2AOfflineQueue::Send(Entry &entry)
{
	// Before the query: a disconnected one answers at once.
	entry.inFlight = true;

	uint64_t id = entry.id;
	g_CS2ADatabase.Query(entry.query.c_str(), [id](ISQLQuery *result) { g_CS2AOfflineQueue.OnAnswer(id, result != nullptr); });
}

void CS2AOfflineQueue::OnAnswer(uint64_t id, bool written)
{
	auto it = std::find_if(m_entries.begin(), m_entries.end(), [id](const Entry &e) { return e.id == id; });
	if (it == m_entries.end())
	{
		return;
	}
	if (!written && !it->cancelled)
	{
		// Only counts as an attempt when the server still answers, an outage must not use them up.
		// One probe covers every write that failed ahead of it, answers come in order.
		it->failed = true;
		if (!m_probing)
		{
			m_probing = true;
			g_CS2ADatabase.Query("SELECT 1", [](ISQLQuery *result) { g_CS2AOfflineQueue.OnProbe(result != nullptr); });
		}
		return;
	}
	std::function<void()> onWritten = std::move(it->onWritten);
	m_entries.erase(it);
	SaveToFile();
	if (written && onWritten)
	{
		onWritten();
	}
}

void CS2AOfflineQueue::OnProbe(bool serverUp)
{
	m_probing = false;
	for (Entry &entry : m_entries)
	{
		if (entry.failed)
		{
			// ProcessQueue sends it again.
			entry.failed = false;
			entry.inFlight = false;
			entry.attempts += serverUp ? 1 : 0;
		}
	}
}

void CS2AOfflineQueue::Cancel(const std::function<bool(const std::string &note)> &match)
{
	const size_t before = m_entries.size();
	m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(),
								   [&match](Entry &e)
								   {
									   if (e.note.empty() || !match(e.note))
									   {
										   return false;
									   }
									   e.cancelled = true;
									   return !e.inFlight || e.failed;
								   }),
					m_entries.end());
	if (m_entries.size() != before && !m_loading)
	{
		SaveToFile();
	}
}

std::string CS2AOfflineQueue::NotLifted(const std::string &prefix) const
{
	std::string sql;
	for (const Entry &entry : m_entries)
	{
		if (entry.note.size() > prefix.size() && entry.note.compare(0, prefix.size(), prefix) == 0)
		{
			sql += " AND NOT (" + entry.note.substr(prefix.size()) + ")";
		}
	}
	return sql;
}

void CS2AOfflineQueue::ProcessQueue()
{
	if (m_entries.empty() || !g_CS2ADatabase.IsConnected())
	{
		return;
	}

	size_t sent = 0;
	size_t dropped = 0;
	bool waiting = false;

	for (size_t i = 0; i < m_entries.size();)
	{
		Entry &entry = m_entries[i];

		// Still waiting on a callback, re-sending now would duplicate the row.
		if (entry.inFlight)
		{
			waiting = true;
			i++;
			continue;
		}

		if (entry.attempts >= kMaxAttempts)
		{
			ReportLostWrite("The database kept refusing a write and it was lost. A ban or block it held lasts only until the server restarts, "
							"check the server log.\n",
							entry.query);
			m_entries.erase(m_entries.begin() + i);
			dropped++;
			continue;
		}

		Send(entry);
		sent++;
		i++;
	}

	// sql_mm before 1.4 only shows a query failed once a later one answers, and on a quiet server there may be none.
	if (waiting && sent == 0)
	{
		g_CS2ADatabase.Query("SELECT 1", [](ISQLQuery *) {});
	}

	if (sent > 0 || dropped > 0)
	{
		MMU_LOG_INFO("Offline queue: sent %zu, dropped %zu, %zu still pending.\n", sent, dropped, m_entries.size());
	}
	if (dropped > 0)
	{
		SaveToFile();
	}
}

void CS2AOfflineQueue::SaveToFile() const
{
	CS2A_ReplaceFile(QueuePath(),
					 [this](std::ostream &file)
					 {
						 for (const Entry &entry : m_entries)
						 {
							 if (!entry.note.empty())
							 {
								 file << kNote << entry.note << "\n";
							 }
							 file << entry.query << "\n" << kDelimiter << "\n";
						 }
					 });
}

void CS2AOfflineQueue::LoadFromFile(const RestoreFn &restore)
{
	std::ifstream file(QueuePath());
	if (!file.is_open())
	{
		return;
	}

	std::string current;
	std::string note;
	std::string line;
	size_t read = 0;
	m_loading = true;
	while (std::getline(file, line))
	{
		if (line == kDelimiter)
		{
			if (!current.empty())
			{
				Entry entry;
				entry.id = m_nextId++;
				entry.query = current;
				entry.note = note;
				if (restore && !note.empty())
				{
					entry.onWritten = restore(note);
				}
				m_entries.push_back(std::move(entry));
				read++;
				current.clear();
			}
			note.clear();
		}
		else if (current.empty() && line.compare(0, kNote.size(), kNote) == 0)
		{
			note = line.substr(kNote.size());
		}
		else
		{
			if (!current.empty())
			{
				current += "\n";
			}
			current += line;
		}
	}

	m_loading = false;
	file.close();
	if (m_entries.size() != read)
	{
		SaveToFile();
	}

	if (!m_entries.empty())
	{
		MMU_LOG_INFO("Loaded %zu queued queries from file.\n", m_entries.size());
	}
}
