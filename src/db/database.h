#ifndef _INCLUDE_CS2A_DATABASE_H_
#define _INCLUDE_CS2A_DATABASE_H_

#include "utils/sql.h"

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

	// Generate SQL fragment matching a Steam authid by suffix (works in both MySQL and SQLite).
	// Returns e.g.: "(authid LIKE 'STEAM_0:0:12345' OR authid LIKE 'STEAM_1:0:12345')"
	static std::string AuthMatch(const char *column, const std::string &escapedSuffix)
	{
		return mmu::sql::AuthMatch(column, escapedSuffix);
	}

	// Create database schema tables if they don't exist.
	void CreateSchema();

private:
	// Build connection params from the loaded config.
	mmu::sql::ConnectParams BuildParams() const;

	mmu::sql::Connection m_conn;
};

extern CS2ADatabase g_CS2ADatabase;

// False when the hostip/hostport convars are missing.
bool CS2A_GetServerAddress(std::string &ip, int &port);

// The sid new rows carry, 0 while ServerId is -1 and not detected yet.
int CS2A_RowServerId();

#endif // _INCLUDE_CS2A_DATABASE_H_
