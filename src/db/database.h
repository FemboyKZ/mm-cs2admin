#ifndef _INCLUDE_CS2A_DATABASE_H_
#define _INCLUDE_CS2A_DATABASE_H_

#include "utils/sql.h"

#include <cstdint>
#include <functional>
#include <string>

class CS2ADatabase
{
public:
	// Acquire sql_mm and select the client from the loaded config.
	// Must be called in AllPluginsLoaded or later.
	bool Init();

	// Connect to the database using the loaded config.
	// Callback fires on the main thread with success/failure.
	void Connect(std::function<void(bool)> callback);

	// Disconnect and clean up.
	void Shutdown();

	void Refresh()
	{
		m_conn.Refresh();
	}

	bool IsConnected() const
	{
		return m_conn.IsConnected();
	}

	// True while an async connect is in flight.
	bool IsConnecting() const
	{
		return m_conn.IsConnecting();
	}

	// Was Init() successful (sql_mm available)?
	bool IsInitialized() const
	{
		return m_conn.IsInitialized();
	}

	bool IsSQLite() const
	{
		return m_conn.IsSQLite();
	}

	bool IsMySQL() const
	{
		return m_conn.IsMySQL();
	}

	// Convenience: run a query with a callback.
	void Query(const char *query, std::function<void(ISQLQuery *)> callback);

	// Escape a string for safe SQL insertion. Also works while disconnected, for queries headed to the offline queue.
	std::string Escape(const char *str);

	// SQL matching `column` against a SteamID in either STEAM_0 or STEAM_1 form.
	std::string MatchAuth(const char *column, uint64_t steamid64);
	std::string MatchAuth(const char *column, const std::string &authid);

	// Create database schema tables if they don't exist.
	void CreateSchema();

private:
	mmu::sql::Connection m_conn;
};

extern CS2ADatabase g_CS2ADatabase;

// False when the hostip/hostport convars are missing.
bool CS2A_GetServerAddress(std::string &ip, int &port);

// This server's sid as SQL. With ServerId -1 a lookup by address, run when the row is written, 0 when not listed.
std::string CS2A_ServerIdSql();

#endif // _INCLUDE_CS2A_DATABASE_H_
