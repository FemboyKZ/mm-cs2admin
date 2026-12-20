#include "weapons.h"

#include <cstring>

const WeaponEntry kWeapons[] = {
	{"weapon_deagle", "Desert Eagle", "Pistols"},
	{"weapon_elite", "Dual Berettas", "Pistols"},
	{"weapon_fiveseven", "Five-SeveN", "Pistols"},
	{"weapon_glock", "Glock-18", "Pistols"},
	{"weapon_tec9", "Tec-9", "Pistols"},
	{"weapon_hkp2000", "P2000", "Pistols"},
	{"weapon_p250", "P250", "Pistols"},
	{"weapon_cz75a", "CZ75-Auto", "Pistols"},
	{"weapon_usp_silencer", "USP-S", "Pistols"},
	{"weapon_revolver", "R8 Revolver", "Pistols"},

	{"weapon_ak47", "AK-47", "Rifles"},
	{"weapon_m4a1", "M4A4", "Rifles"},
	{"weapon_m4a1_silencer", "M4A1-S", "Rifles"},
	{"weapon_aug", "AUG", "Rifles"},
	{"weapon_sg556", "SG 553", "Rifles"},
	{"weapon_famas", "Famas", "Rifles"},
	{"weapon_galilar", "Galil AR", "Rifles"},

	{"weapon_awp", "AWP", "Snipers"},
	{"weapon_ssg08", "SSG 08", "Snipers"},
	{"weapon_scar20", "SCAR-20", "Snipers"},
	{"weapon_g3sg1", "G3SG1", "Snipers"},

	{"weapon_mac10", "MAC-10", "SMGs"},
	{"weapon_mp9", "MP9", "SMGs"},
	{"weapon_mp7", "MP7", "SMGs"},
	{"weapon_mp5sd", "MP5-SD", "SMGs"},
	{"weapon_ump45", "UMP-45", "SMGs"},
	{"weapon_p90", "P90", "SMGs"},
	{"weapon_bizon", "PP-Bizon", "SMGs"},

	{"weapon_nova", "Nova", "Heavy"},
	{"weapon_xm1014", "XM1014", "Heavy"},
	{"weapon_mag7", "MAG-7", "Heavy"},
	{"weapon_sawedoff", "Sawed-Off", "Heavy"},
	{"weapon_m249", "M249", "Heavy"},
	{"weapon_negev", "Negev", "Heavy"},

	{"weapon_hegrenade", "HE Grenade", "Grenades"},
	{"weapon_flashbang", "Flashbang", "Grenades"},
	{"weapon_smokegrenade", "Smoke Grenade", "Grenades"},
	{"weapon_molotov", "Molotov", "Grenades"},
	{"weapon_incgrenade", "Incendiary", "Grenades"},
	{"weapon_decoy", "Decoy", "Grenades"},

	{"item_kevlar", "Kevlar Vest", "Equipment"},
	{"item_assaultsuit", "Kevlar + Helmet", "Equipment"},
	{"item_defuser", "Defuser", "Equipment"},
	{"weapon_taser", "Zeus x27", "Equipment"},
	{"weapon_knife", "Knife", "Equipment"},
};

const int kWeaponCount = sizeof(kWeapons) / sizeof(kWeapons[0]);

int WeaponGearSlot(const char *classname)
{
	for (int i = 0; i < kWeaponCount; i++)
	{
		const WeaponEntry &w = kWeapons[i];
		if (strcmp(w.classname, classname) != 0)
		{
			continue;
		}
		if (!strcmp(w.category, "Pistols"))
		{
			return 1;
		}
		if (!strcmp(w.category, "Rifles") || !strcmp(w.category, "Snipers") || !strcmp(w.category, "SMGs") || !strcmp(w.category, "Heavy"))
		{
			return 0;
		}
		return -1;
	}
	return -1;
}
