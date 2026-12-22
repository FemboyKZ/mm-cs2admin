#ifndef _INCLUDE_CS2A_REPLACE_FILE_H_
#define _INCLUDE_CS2A_REPLACE_FILE_H_

#include "utils/log.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>

// Writes a temp file and renames it over `path`, so a crash mid-write can't leave a truncated file.
// A symlink is followed to its target, which a server may keep on a volume that outlives it.
inline void CS2A_ReplaceFile(const std::string &path, const std::function<void(std::ostream &)> &write)
{
	std::error_code ec;
	const std::filesystem::path target = std::filesystem::weakly_canonical(path, ec);
	const std::filesystem::path real = ec ? std::filesystem::path(path) : target;
	std::filesystem::path tmpPath = real;
	tmpPath += ".tmp";

	{
		std::ofstream file(tmpPath, std::ios::trunc);
		if (file.is_open())
		{
			write(file);
		}
		// A full disk may only show at the flush.
		file.close();
		if (!file)
		{
			MMU_LOG_WARN("Could not write %s.tmp\n", path.c_str());
			return;
		}
	}

	std::filesystem::rename(tmpPath, real, ec);
	if (ec)
	{
		MMU_LOG_WARN("Could not replace %s\n", path.c_str());
	}
}

#endif // _INCLUDE_CS2A_REPLACE_FILE_H_
