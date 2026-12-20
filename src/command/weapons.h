#ifndef _INCLUDE_CS2A_WEAPONS_H_
#define _INCLUDE_CS2A_WEAPONS_H_

// Giveable items grouped by category for the !give picker.
// Classnames and display names follow CS2Fixes' weapon table.
// Cosmetic knife variants are collapsed to a single "Knife" since GiveNamedItem("weapon_knife") covers them.
struct WeaponEntry
{
	const char *classname;
	const char *display;
	const char *category;
};

extern const WeaponEntry kWeapons[];
extern const int kWeaponCount;

// 0 primary, 1 pistol, -1 anything else.
int WeaponGearSlot(const char *classname);

#endif // _INCLUDE_CS2A_WEAPONS_H_
