# API

Other Metamod: Source plugins can access public methods found in [ics2admin.h](https://github.com/FemboyKZ/mm-utils/blob/master/interfaces/cs2admin/ics2admin.h) and [forwards.h](https://github.com/FemboyKZ/mm-utils/blob/master/interfaces/cs2admin/forwards.h)

```cpp
#include "interfaces/cs2admin/ics2admin.h"

// In AllPluginsLoaded or later:
ICS2Admin *admin = (ICS2Admin *)g_SMAPI->MetaFactory(
    CS2ADMIN_INTERFACE, nullptr, nullptr);

if (admin && admin->HasFlag(slot, CS2ADMIN_FLAG_BAN))
    // player can ban
```

```cpp
#include "interfaces/cs2admin/forwards.h"

ICS2AdminForwards *fwd = (ICS2AdminForwards *)g_SMAPI->MetaFactory(
    CS2ADMIN_FORWARDS_INTERFACE, nullptr, nullptr);
```

Forwards for bans, kicks, slays, comm blocks and map changes can block the action, the rest only notify.

A mute or gag read back from the database, like when its player rejoins, fires no forward, only its end does. `IsMuted` and `IsGagged` tell which are in force.
