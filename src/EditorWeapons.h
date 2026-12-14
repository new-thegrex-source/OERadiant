#pragma once
#include <windows.h>
#include <optional>
#include "EditorWeaponsResource.h"

bool OpenJ2meWeaponEditor(HINSTANCE instance,HWND owner);

struct J2mePickupPlacement { unsigned weapon,x,y; };
std::optional<J2mePickupPlacement> OpenJ2mePickupEditor(HINSTANCE instance,HWND owner,unsigned x,unsigned y);
