#ifndef _INCLUDE_CS2A_KV_TREE_H_
#define _INCLUDE_CS2A_KV_TREE_H_

#include <string>
#include <vector>

// A tree, since kv::ParseSection names only the innermost section and group overrides need their group's.
struct KvNode
{
	std::string key;
	std::string value;
	bool section = false;
	std::vector<KvNode> children;
};

// What sits directly inside the file's root sections, all of them, as Valve's KeyValues chains them as peers.
// False when the file can't be opened.
bool CS2A_LoadKvEntries(const std::string &path, std::vector<KvNode> &entries);

#endif // _INCLUDE_CS2A_KV_TREE_H_
