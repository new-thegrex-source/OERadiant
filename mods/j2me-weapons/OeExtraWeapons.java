import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;

/** Additional OE2 player slots share stock animations but keep their own combat stats. */
public final class OeExtraWeapons {
    private static final int FIRST_SLOT = 11;
    private static final int EXTRA_COUNT = 4;
    private static final int STOCK_ROWS = 34;
    private static final int RECORD_SIZE = 10;

    private static final String[] names = new String[EXTRA_COUNT];
    private static final byte[] templates = new byte[EXTRA_COUNT];

    private OeExtraWeapons() {}

    public static boolean extra(int slot) {
        return slot >= FIRST_SLOT && slot < FIRST_SLOT + EXTRA_COUNT;
    }

    public static boolean enabled(int slot) {
        return !extra(slot) || names[slot - FIRST_SLOT] != null;
    }

    public static String name(int slot) {
        return extra(slot) ? names[slot - FIRST_SLOT] : null;
    }

    public static int template(int slot) {
        return extra(slot) ? templates[slot - FIRST_SLOT] : slot;
    }

    public static int stats(int slot) {
        return extra(slot) ? STOCK_ROWS + slot - FIRST_SLOT : slot;
    }

    public static int allowedSlots(int bits) {
        for (int slot = FIRST_SLOT; slot < FIRST_SLOT + EXTRA_COUNT; slot++) {
            if (!enabled(slot)) bits &= ~(1 << slot);
        }
        return bits;
    }

    public static int loadedSlot(int slot, int bits) {
        if (enabled(slot)) return slot;
        for (int candidate = 0; candidate < FIRST_SLOT + EXTRA_COUNT; candidate++) {
            if ((bits & (1 << candidate)) != 0) return candidate;
        }
        return 0;
    }

    public static byte[] data(byte[] stock) {
        if (stock == null || stock.length != STOCK_ROWS * RECORD_SIZE) return stock;

        byte[] all = new byte[(STOCK_ROWS + EXTRA_COUNT) * RECORD_SIZE];
        System.arraycopy(stock, 0, all, 0, stock.length);
        InputStream resource = new OeExtraWeapons().getClass().getResourceAsStream("/oe-weapons.bin");
        if (resource == null) return all;

        DataInputStream input = new DataInputStream(resource);
        byte[] extraStats = new byte[EXTRA_COUNT * RECORD_SIZE];
        byte[] extraTemplates = new byte[EXTRA_COUNT];
        String[] extraNames = new String[EXTRA_COUNT];
        try {
            if (input.readInt() != 0x4f455731) return all;
            for (int i = 0; i < EXTRA_COUNT; i++) {
                final int active = input.readUnsignedByte();
                final int template = input.readUnsignedByte();
                if (active > 1 || template >= FIRST_SLOT) return all;
                extraTemplates[i] = (byte)template;
                input.readFully(extraStats, i * RECORD_SIZE, RECORD_SIZE);
                char[] name = new char[input.readUnsignedByte()];
                for (int c = 0; c < name.length; c++) name[c] = (char)input.readUnsignedByte();
                if (active != 0 && name.length != 0 && validStats(extraStats, i * RECORD_SIZE)) {
                    extraNames[i] = new String(name);
                }
            }
            if (input.read() != -1) return all;
            System.arraycopy(extraStats, 0, all, stock.length, extraStats.length);
            System.arraycopy(extraNames, 0, names, 0, names.length);
            System.arraycopy(extraTemplates, 0, templates, 0, templates.length);
        } catch (IOException invalid) {
            // A missing or malformed optional resource leaves every extra slot disabled.
        } finally {
            try { input.close(); } catch (IOException ignored) {}
        }
        return all;
    }

    private static boolean validStats(byte[] stats, int row) {
        return stats[row] >= 0 && stats[row + 1] >= stats[row] &&
            stats[row + 2] >= 0 && stats[row + 3] >= stats[row + 2] && stats[row + 3] <= 15 &&
            stats[row + 4] >= 0 && stats[row + 5] >= 0 && stats[row + 5] <= 6 &&
            stats[row + 6] >= 0 && stats[row + 6] <= 99 && stats[row + 7] >= 0 &&
            stats[row + 8] >= 1 && stats[row + 9] >= 0;
    }
}
