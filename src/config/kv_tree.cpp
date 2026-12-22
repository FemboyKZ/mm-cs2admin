#include "kv_tree.h"

#include "utils/kv_parser.h"
#include "utils/log.h"

#include <fstream>

// Returns what ended the list, a closing brace or the end of the file.
static kv::TokenType ReadChildren(std::istream &in, std::vector<KvNode> &out)
{
	kv::Token tok = kv::NextToken(in);
	while (tok.kind != kv::TokenType::EndOfFile && tok.kind != kv::TokenType::CloseBrace)
	{
		if (tok.kind != kv::TokenType::String)
		{
			tok = kv::NextToken(in);
			continue;
		}
		KvNode node;
		node.key = tok.value;
		kv::Token next = kv::NextToken(in);
		if (next.kind == kv::TokenType::OpenBrace)
		{
			node.section = true;
			if (ReadChildren(in, node.children) == kv::TokenType::EndOfFile)
			{
				MMU_LOG_WARN("Config: the file ends inside \"%s\", a } is missing.\n", node.key.c_str());
			}
		}
		else if (next.kind == kv::TokenType::String)
		{
			node.value = next.value;
		}
		else
		{
			// Dropped rather than read as "", which would open an override to everyone.
			MMU_LOG_WARN("Config: \"%s\" has no value.\n", node.key.c_str());
			tok = next;
			continue;
		}
		out.push_back(std::move(node));
		tok = kv::NextToken(in);
	}
	return tok.kind;
}

bool CS2A_LoadKvEntries(const std::string &path, std::vector<KvNode> &entries)
{
	std::ifstream file(path);
	if (!file.is_open())
	{
		return false;
	}
	std::vector<KvNode> roots;
	if (ReadChildren(file, roots) == kv::TokenType::CloseBrace)
	{
		MMU_LOG_WARN("%s: stray } on line %d, what comes after it is not read.\n", path.c_str(), kv::LineNumber(file));
	}
	for (KvNode &root : roots)
	{
		if (!root.section)
		{
			MMU_LOG_WARN("%s: \"%s\" is outside of any section, ignored.\n", path.c_str(), root.key.c_str());
		}
		for (KvNode &child : root.children)
		{
			entries.push_back(std::move(child));
		}
	}
	return true;
}
