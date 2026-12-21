#ifndef _INCLUDE_CS2A_PENDING_STORE_H_
#define _INCLUDE_CS2A_PENDING_STORE_H_

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

// Writes the database has not confirmed yet, enforced from memory until then.
template<typename T>
class PendingStore
{
public:
	// Returns the callback that drops it once written.
	std::function<void()> Add(T item)
	{
		const uint64_t id = m_nextId++;
		m_items.push_back({id, std::move(item)});
		return [this, id]()
		{ m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [id](const Slot &s) { return s.id == id; }), m_items.end()); };
	}

	template<typename Pred>
	void EraseIf(Pred pred)
	{
		m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [&pred](const Slot &s) { return pred(s.item); }), m_items.end());
	}

	template<typename Pred>
	bool Any(Pred pred) const
	{
		return std::any_of(m_items.begin(), m_items.end(), [&pred](const Slot &s) { return pred(s.item); });
	}

	template<typename Fn>
	void ForEach(Fn fn) const
	{
		for (const Slot &s : m_items)
		{
			fn(s.item);
		}
	}

private:
	struct Slot
	{
		uint64_t id;
		T item;
	};

	std::vector<Slot> m_items;
	uint64_t m_nextId = 1;
};

#endif // _INCLUDE_CS2A_PENDING_STORE_H_
