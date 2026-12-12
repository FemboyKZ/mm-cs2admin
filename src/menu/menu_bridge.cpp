#include "menu_bridge.h"
#include "utils/log.h"
#include "src/config/config.h"

#include <memory>

AdminMenuBridge g_AdminMenus;

// How long an admin menu stays on screen before timing out (seconds).
static constexpr float kMenuDuration = 30.0f;

void AdminMenuBridge::Init()
{
	Refresh();
}

void AdminMenuBridge::Refresh()
{
	switch (m_menus.Refresh())
	{
		case mmu::BridgeChange::Unloaded:
			MMU_LOG_WARN("mm-cs2menus unloaded - admin menus disabled.\n");
			break;
		case mmu::BridgeChange::Loaded:
			MMU_LOG_INFO("mm-cs2menus found - menus enabled.\n");
			break;
		case mmu::BridgeChange::Unchanged:
			break;
	}
}

void AdminMenuBridge::Shutdown()
{
	m_menus.Shutdown();
}

bool AdminMenuBridge::Available() const
{
	return m_menus.Available();
}

void AdminMenuBridge::CancelMenu(int slot)
{
	if (m_menus && mmu::ValidSlot(slot))
	{
		m_menus->CancelMenu(slot);
	}
}

void AdminMenuBridge::Suspend(int slot)
{
	if (m_menus && mmu::ValidSlot(slot))
	{
		m_menus->SuspendMenu(slot);
	}
}

void AdminMenuBridge::Resume(int slot)
{
	if (m_menus && mmu::ValidSlot(slot))
	{
		m_menus->ResumeMenu(slot);
	}
}

bool AdminMenuBridge::ShowMenu(int slot, const char *title, const std::vector<AdminMenuItem> &items, SelectFn onSelect, const Options &options)
{
	if (!m_menus || !mmu::ValidSlot(slot))
	{
		return false;
	}
	MenuSpec spec;
	spec.title = title;
	spec.layout = options.layout;
	spec.tiles = options.tiles;
	spec.image = options.image;
	spec.indexDelimiter = options.mapList ? '_' : 0;
	for (const AdminMenuItem &item : items)
	{
		MenuItem out;
		out.id = item.info;
		out.text = item.text;
		out.sub = item.subtext;
		out.section = item.section;
		out.image = item.image;
		out.disabled = item.disabled;
		if (item.pinned && spec.pinned.empty())
		{
			spec.pinned = item.info;
		}
		spec.items.push_back(std::move(out));
	}
	// The caller gets each item's info tag back, so flow code doesn't track indices itself.
	spec.onSelect = [onSelect](MenuHandle, int s, int item, const std::string &info)
	{
		if (onSelect)
		{
			onSelect(s, item, info);
		}
	};
	return Present(slot, std::move(spec), options);
}

bool AdminMenuBridge::ShowForm(int slot, const char *title, const std::vector<AdminFormField> &fields, const char *confirmText, ConfirmFn onConfirm,
							   const Options &options)
{
	if (!m_menus || !mmu::ValidSlot(slot))
	{
		return false;
	}
	MenuSpec spec;
	spec.title = title;
	// The fields change in place, the values kept here for the Confirm row.
	auto values = std::make_shared<std::vector<int>>();
	for (const AdminFormField &field : fields)
	{
		MenuItem out;
		out.text = field.text;
		out.kind = field.options.empty() ? MenuItemKind::Toggle : MenuItemKind::Choice;
		out.options = field.options;
		out.value = field.value;
		values->push_back(field.value);
		spec.items.push_back(std::move(out));
	}
	MenuItem confirm;
	confirm.text = confirmText;
	spec.items.push_back(std::move(confirm));
	const int confirmItem = static_cast<int>(fields.size());
	spec.onChange = [values](MenuHandle, int, int item, const std::string &, int value)
	{
		if (item >= 0 && item < static_cast<int>(values->size()))
		{
			(*values)[item] = value;
		}
	};
	spec.onSelect = [onConfirm, values, confirmItem](MenuHandle, int s, int item, const std::string &)
	{
		if (item == confirmItem && onConfirm)
		{
			onConfirm(s, *values);
		}
	};
	return Present(slot, std::move(spec), options);
}

bool AdminMenuBridge::Present(int slot, MenuSpec spec, const Options &options)
{
	spec.keepOpen = options.keepOpen;
	spec.duration = kMenuDuration;
	if (options.rebuild)
	{
		std::function<void(int)> rebuild = options.rebuild;
		spec.onRefresh = [this, rebuild](MenuHandle, int s)
		{
			m_rebuilding[s] = true;
			rebuild(s);
			m_rebuilding[s] = false;
		};
	}
	const MenuShow how = m_rebuilding[slot] ? MenuShow::Replace : options.push ? MenuShow::Push : MenuShow::Display;
	return m_menus.Show(slot, std::move(spec), how) != kInvalidMenuHandle;
}
