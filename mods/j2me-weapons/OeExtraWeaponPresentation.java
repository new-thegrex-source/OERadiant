import java.io.IOException;
import java.io.InputStream;

/** Java ME hooks shared by world objects, HUD notifications and the weapons menu. */
public final class OeExtraWeaponPresentation {
    private static final int FIRST_SLOT = 11;
    private static final int SLOT_COUNT = 4;
    private static final int NAME_BASE = 700;
    private static final byte[] placements = readPlacements();

    private OeExtraWeaponPresentation() {}

    private static byte[] readPlacements() {
        InputStream input = new OeExtraWeaponPresentation().getClass()
                .getResourceAsStream("/oe-weapon-pickups.bin");
        if (input == null) return null;
        try {
            if (input.read() != 'O' || input.read() != 'E' ||
                input.read() != 'P' || input.read() != '1') return null;
            byte[] data = new byte[SLOT_COUNT * 3];
            for (int i = 0; i < data.length; i++) {
                int value = input.read();
                if (value < 0) return null;
                data[i] = (byte)value;
            }
            if (input.read() != -1) return null;
            for (int i = 0; i < SLOT_COUNT; i++) {
                int map = data[3 * i] & 255;
                if (map == 255 && data[3 * i + 1] == -1 && data[3 * i + 2] == -1) {
                    data[3 * i] = 0;
                    continue;
                }
                if (map > 7) return null;
                for (int j = 0; map != 0 && j < i; j++) {
                    if (data[3 * i] == data[3 * j] && data[3 * i + 1] == data[3 * j + 1] &&
                        data[3 * i + 2] == data[3 * j + 2]) return null;
                }
            }
            return data;
        } catch (IOException ignored) {
            return null;
        } finally {
            try { input.close(); } catch (IOException ignored) {}
        }
    }

    public static int weaponAt(int map, int sprite) {
        if (map < 1 || map > 7 || placements == null) return -1;
        for (int i = 0; i < SLOT_COUNT; i++) {
            int offset = 3 * i;
            int number = (placements[offset + 1] & 255) | ((placements[offset + 2] & 255) << 8);
            if ((placements[offset] & 255) == map && number == sprite && OeExtraWeapons.enabled(FIRST_SLOT + i))
                return FIRST_SLOT + i;
        }
        return -1;
    }

    public static int nameIndex(int slot) {
        return NAME_BASE + slot - FIRST_SLOT;
    }

    public static boolean appendName(int group, int index, StringBuffer out) {
        if (group != 5 || index < NAME_BASE || index >= NAME_BASE + SLOT_COUNT) return false;
        String title = OeExtraWeapons.name(FIRST_SLOT + index - NAME_BASE);
        if (title == null) return false;
        out.append(title);
        return true;
    }

    public static int pickupAmmo(int slot, int cost) {
        if (slot < FIRST_SLOT || slot >= FIRST_SLOT + SLOT_COUNT) return slot;
        int template = OeExtraWeapons.template(slot);
        return cost > template ? cost : template;
    }
}
