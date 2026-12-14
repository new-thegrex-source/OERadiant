import java.io.IOException;
import java.io.InputStream;

/** Extra per-wall materials for the retail OE2 renderer. */
public final class OEWallTextures {
    private static final int STOCK = 255;
    private static final int MAX_FACE_BYTES = 750 * 2;
    private static byte[] faces;
    private static int length;
    private static int level = -1;

    private OEWallTextures() {}

    private static void load(int map) {
        level = map;
        faces = null;
        length = 0;
        InputStream input = new OEWallTextures().getClass()
                .getResourceAsStream("/oe-walltex-" + map + ".bin");
        if (input == null) return;
        try {
            byte[] data = new byte[MAX_FACE_BYTES];
            int used = 0;
            while (used < data.length) {
                int count = input.read(data, used, data.length - used);
                if (count < 0) break;
                if (count == 0) return;
                used += count;
            }
            if ((used & 1) != 0 || (used == data.length && input.read() != -1)) return;
            faces = data;
            length = used;
        } catch (IOException ignored) {
        } finally {
            try {
                input.close();
            } catch (IOException ignored) {}
        }
    }

    private static int resolve(int index, int stock) {
        if (faces == null || index < 0 || index >= length) return stock;
        int texture = faces[index] & 255;
        return texture == STOCK ? stock : texture;
    }

    public static void preload(int line, int packed) {
        if (line == 0 || level != k.aw) load(k.aw);
        int stockFront = k.c[(packed >> 4) & 15];
        int stockBack = k.c[packed & 15];
        int front = resolve(2 * line, stockFront);
        int back = resolve(2 * line + 1, stockBack);
        k.e(stockFront);
        k.e(stockBack);
        if (front != stockFront) k.e(front);
        if (back != stockBack) k.e(back);
    }

    public static int front(int line, int packed) {
        return resolve(2 * line, k.c[(packed >> 4) & 15]);
    }

    public static int back(int line, int packed) {
        return resolve(2 * line + 1, k.c[packed & 15]);
    }
}
