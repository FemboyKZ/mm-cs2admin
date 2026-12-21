#include "weapons.h"

#include <cstring>

const WeaponEntry kWeapons[] = {
	{"weapon_deagle", "Desert Eagle", "Pistols", 1},
	{"weapon_elite", "Dual Berettas", "Pistols", 1},
	{"weapon_fiveseven", "Five-SeveN", "Pistols", 1},
	{"weapon_glock", "Glock-18", "Pistols", 1},
	{"weapon_tec9", "Tec-9", "Pistols", 1},
	{"weapon_hkp2000", "P2000", "Pistols", 1},
	{"weapon_p250", "P250", "Pistols", 1},
	{"weapon_cz75a", "CZ75-Auto", "Pistols", 1},
	{"weapon_usp_silencer", "USP-S", "Pistols", 1},
	{"weapon_revolver", "R8 Revolver", "Pistols", 1},

	{"weapon_ak47", "AK-47", "Rifles", 0},
	{"weapon_m4a1", "M4A4", "Rifles", 0},
	{"weapon_m4a1_silencer", "M4A1-S", "Rifles", 0},
	{"weapon_aug", "AUG", "Rifles", 0},
	{"weapon_sg556", "SG 553", "Rifles", 0},
	{"weapon_famas", "Famas", "Rifles", 0},
	{"weapon_galilar", "Galil AR", "Rifles", 0},

	{"weapon_awp", "AWP", "Snipers", 0},
	{"weapon_ssg08", "SSG 08", "Snipers", 0},
	{"weapon_scar20", "SCAR-20", "Snipers", 0},
	{"weapon_g3sg1", "G3SG1", "Snipers", 0},

	{"weapon_mac10", "MAC-10", "SMGs", 0},
	{"weapon_mp9", "MP9", "SMGs", 0},
	{"weapon_mp7", "MP7", "SMGs", 0},
	{"weapon_mp5sd", "MP5-SD", "SMGs", 0},
	{"weapon_ump45", "UMP-45", "SMGs", 0},
	{"weapon_p90", "P90", "SMGs", 0},
	{"weapon_bizon", "PP-Bizon", "SMGs", 0},

	{"weapon_nova", "Nova", "Heavy", 0},
	{"weapon_xm1014", "XM1014", "Heavy", 0},
	{"weapon_mag7", "MAG-7", "Heavy", 0},
	{"weapon_sawedoff", "Sawed-Off", "Heavy", 0},
	{"weapon_m249", "M249", "Heavy", 0},
	{"weapon_negev", "Negev", "Heavy", 0},

	{"weapon_hegrenade", "HE Grenade", "Grenades", -1},
	{"weapon_flashbang", "Flashbang", "Grenades", -1},
	{"weapon_smokegrenade", "Smoke Grenade", "Grenades", -1},
	{"weapon_molotov", "Molotov", "Grenades", -1},
	{"weapon_incgrenade", "Incendiary", "Grenades", -1},
	{"weapon_decoy", "Decoy", "Grenades", -1},

	{"item_kevlar", "Kevlar Vest", "Equipment", -1},
	{"item_assaultsuit", "Kevlar + Helmet", "Equipment", -1},
	{"item_defuser", "Defuser", "Equipment", -1},
	{"weapon_taser", "Zeus x27", "Equipment", -1},
	{"weapon_knife", "Knife", "Equipment", -1},
};

const int kWeaponCount = sizeof(kWeapons) / sizeof(kWeapons[0]);

int WeaponGearSlot(const char *classname)
{
	for (int i = 0; i < kWeaponCount; i++)
	{
		if (strcmp(kWeapons[i].classname, classname) == 0)
		{
			return kWeapons[i].gearSlot;
		}
	}
	return -1;
}
