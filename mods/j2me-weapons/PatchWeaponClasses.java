import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.lang.reflect.Method;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import jdk.internal.org.objectweb.asm.ClassReader;
import jdk.internal.org.objectweb.asm.ClassWriter;
import jdk.internal.org.objectweb.asm.Opcodes;
import jdk.internal.org.objectweb.asm.tree.*;

/** Patches the class profile of the OE2 v481 retail J2ME game. */
public final class PatchWeaponClasses implements Opcodes {
    private static final String HELPER = "OeExtraWeapons";
    private static final int SLOT_COUNT = 15;
    private static final Map<String,String> PROFILE = profile();

    private static Map<String,String> profile() {
        Map<String,String> entries = new TreeMap<String,String>();
        entries.put("App", "20d8d42da007a710480c7c0346b28641a5b56d2db0d897aa72d81af3a8b3e621");
        entries.put("a", "9d7d2749b41ec38d4ca13ee03e44b65e75c80c4f4a49d625efe8a45505bd1f62");
        entries.put("u", "70865bb8d088556be01fd3dae98b80f46d30eed4168dd9b538efa19af6266ba0");
        entries.put("v", "e9a65495b997d419361bc8813d9ccb57956c4d9cf2904b3930b9324b7df348ed");
        entries.put("q", "e0e29d7419a5e21c55a17f5cc56c5f8039e92eb66d0f73608962ac392c28640a");
        entries.put("e", "a2d5e3203d21af801302e4d392c7e44ed2f876ed22616b5a5548b8f13b2e79a8");
        entries.put("l", "32ef60408c0cc8cb25c60dea973fbb9b2908eb6112497d33723d0abeeb9cb9a3");
        entries.put("s", "a653b9c5e4120869112de8509fb6266291b986b72a1f9c80efc4737fc11e9c99");
        entries.put("p", "f0ecde14923c6af92a0ab079ad52165bc08970b396d7a36679843a6f15d61bfc");
        entries.put("r", "b1825a8788615018a07c681360218bf6aa428c7d9bfa81a2facdae6ad7ce1226");
        return Collections.unmodifiableMap(entries);
    }

    private static MethodNode method(ClassNode cls, String name, String descriptor) {
        for (MethodNode m : cls.methods) {
            if (m.name.equals(name) && m.desc.equals(descriptor)) return m;
        }
        throw new IllegalStateException("Missing method " + cls.name + "." + name + descriptor);
    }

    private static boolean field(AbstractInsnNode insn, int opcode, String owner, String name, String desc) {
        if (!(insn instanceof FieldInsnNode)) return false;
        FieldInsnNode ref = (FieldInsnNode)insn;
        return ref.getOpcode() == opcode && ref.owner.equals(owner) && ref.name.equals(name) && ref.desc.equals(desc);
    }

    private static List<FieldInsnNode> fields(MethodNode m, int opcode, String owner, String name, String desc) {
        List<FieldInsnNode> result = new ArrayList<>();
        for (AbstractInsnNode insn : m.instructions.toArray()) {
            if (field(insn, opcode, owner, name, desc)) result.add((FieldInsnNode)insn);
        }
        return result;
    }

    private static void expect(MethodNode m, int actual, int expected) {
        if (actual != expected) throw new IllegalStateException("Unexpected instructions in " + m.name + m.desc +
            " (" + actual + " instead of " + expected + ")");
    }

    private static AbstractInsnNode next(AbstractInsnNode insn) {
        do { insn = insn.getNext(); } while (insn != null && insn.getOpcode() < 0);
        return insn;
    }

    private static AbstractInsnNode previous(AbstractInsnNode insn) {
        do { insn = insn.getPrevious(); } while (insn != null && insn.getOpcode() < 0);
        return insn;
    }

    private static MethodInsnNode helper(String name, String desc) {
        return new MethodInsnNode(INVOKESTATIC, HELPER, name, desc, false);
    }

    private static boolean literal(AbstractInsnNode insn, int value) {
        return insn instanceof IntInsnNode && ((IntInsnNode)insn).operand == value;
    }

    private static List<FieldInsnNode> weaponReads(MethodNode m, int expected) {
        List<FieldInsnNode> matches = fields(m, GETFIELD, "q", "g", "I");
        expect(m, matches.size(), expected);
        return matches;
    }

    private static void playerReads(MethodNode m, String... route) {
        List<FieldInsnNode> matches = weaponReads(m, route.length);
        for (int i = 0; i < route.length; i++) {
            if (route[i] != null) m.instructions.insert(matches.get(i), helper(route[i], "(I)I"));
        }
    }

    private static void patchCombat(ClassNode cls) {
        MethodNode init = method(cls, "<clinit>", "()V");
        List<FieldInsnNode> stockStats = fields(init, GETSTATIC, "App", "e", "[B");
        expect(init, stockStats.size(), 1);
        init.instructions.insert(stockStats.get(0), helper("data", "([B)[B"));

        MethodNode start = method(cls, "a", "(Ls;Ls;II)V");
        List<FieldInsnNode> modes = fields(start, PUTSTATIC, "u", "t", "I");
        List<FieldInsnNode> offset = fields(start, PUTSTATIC, "u", "u", "I");
        expect(start, modes.size(), 2);
        expect(start, offset.size(), 1);
        AbstractInsnNode multiply = previous(offset.get(0));
        AbstractInsnNode ten = previous(multiply);
        AbstractInsnNode mode = previous(ten);
        if (multiply.getOpcode() != IMUL || !literal(ten, 10) || !field(mode, GETSTATIC, "u", "t", "I"))
            throw new IllegalStateException("Unexpected combat stat offset");
        for (AbstractInsnNode insn : new AbstractInsnNode[]{mode, ten, multiply, offset.get(0)})
            start.instructions.remove(insn);
        for (int i = 0; i < modes.size(); i++) {
            InsnList track = new InsnList();
            track.add(new InsnNode(DUP));
            if (i == 0) track.add(helper("stats", "(I)I"));
            track.add(new IntInsnNode(BIPUSH, 10));
            track.add(new InsnNode(IMUL));
            track.add(new FieldInsnNode(PUTSTATIC, "u", "u", "I"));
            if (i == 0) track.add(helper("template", "(I)I"));
            start.instructions.insertBefore(modes.get(i), track);
        }
        playerReads(method(cls, "b", "(Ls;)I"), "stats", "template");
        playerReads(method(cls, "d", "()V"), "template");
        MethodNode info = method(cls, "a", "(I)Ljava/lang/StringBuffer;");
        int infoReads = 0;
        for (AbstractInsnNode insn : info.instructions.toArray()) {
            if (!(insn instanceof VarInsnNode) || insn.getOpcode() != ILOAD || ((VarInsnNode)insn).var != 0) continue;
            AbstractInsnNode use = next(insn);
            boolean stats = (literal(use, 10) && next(use).getOpcode() == IMUL) || accuracyCall(use);
            info.instructions.insert(insn, helper(stats ? "stats" : "template", "(I)I"));
            infoReads++;
        }
        expect(info, infoReads, 8);
    }

    private static boolean accuracyCall(AbstractInsnNode insn) {
        if (!(insn instanceof MethodInsnNode)) return false;
        MethodInsnNode call = (MethodInsnNode)insn;
        return call.owner.equals("u") && call.name.equals("a") && call.desc.equals("(I)S");
    }

    private static void qReads(MethodNode m, String... route) {
        List<FieldInsnNode> matches = weaponReads(m, route.length);
        for (int i = 0; i < route.length; i++) {
            if (route[i] == null) continue;
            m.instructions.insertBefore(matches.get(i), new InsnNode(DUP));
            m.instructions.insert(matches.get(i), new MethodInsnNode(INVOKESTATIC, "q", route[i], "(Lq;I)I", false));
        }
    }

    private static void qResolver(ClassNode cls, String method, String target) {
        MethodNode m = new MethodNode(ACC_PRIVATE | ACC_STATIC, method, "(Lq;I)I", null, null);
        LabelNode player = new LabelNode();
        m.instructions.add(new VarInsnNode(ALOAD, 0));
        m.instructions.add(new FieldInsnNode(GETSTATIC, "v", "b", "Lq;"));
        m.instructions.add(new JumpInsnNode(IF_ACMPEQ, player));
        m.instructions.add(new VarInsnNode(ILOAD, 1));
        m.instructions.add(new InsnNode(IRETURN));
        m.instructions.add(player);
        m.instructions.add(new VarInsnNode(ILOAD, 1));
        m.instructions.add(helper(target, "(I)I"));
        m.instructions.add(new InsnNode(IRETURN));
        cls.methods.add(m);
    }

    private static void patchDamage(ClassNode cls) {
        qReads(method(cls, "b", "(Lq;Lq;ZI)I"), "oePlayerStats", "oePlayerStats", "oeTemplate", "oeTemplate", null);
        qReads(method(cls, "a", "(Lq;Lq;ZI)I"), "oePlayerStats", "oeTemplate", "oeTemplate",
            null, null, null, null, null, "oePlayerStats");
        playerReads(method(cls, "a", "(ILq;I)I"), "template", "template", "template");
        qResolver(cls, "oePlayerStats", "stats");
        qResolver(cls, "oeTemplate", "template");
    }

    private static void patchCycle(MethodNode m, boolean ascending) {
        int bounds = 0, stats = 0;
        for (AbstractInsnNode insn : m.instructions.toArray()) {
            if (!ascending && literal(insn, 10) && next(insn).getOpcode() != IMUL) {
                ((IntInsnNode)insn).operand = SLOT_COUNT - 1;
                bounds++;
            }
            if (ascending && literal(insn, 11) && next(insn).getOpcode() == IF_ICMPGE) {
                ((IntInsnNode)insn).operand = SLOT_COUNT;
                bounds++;
            }
            if (literal(insn, 10) && next(insn).getOpcode() == IMUL) {
                m.instructions.insertBefore(insn, helper("stats", "(I)I"));
                stats++;
            }
        }
        expect(m, bounds, ascending ? 1 : 2);
        expect(m, stats, 2);
    }

    private static void patchPlayer(ClassNode cls) {
        patchCycle(method(cls, "i", "()V"), false);
        patchCycle(method(cls, "j", "()V"), true);
        playerReads(method(cls, "g", "()V"), "template");
        MethodNode attack = method(cls, "a", "(Ls;II)Z");
        playerReads(attack, null, "template", "template", "template", "stats", "template");
        // Only the original wand slot depends on the story event that grants the wand.
        List<FieldInsnNode> wandGate = fields(attack, GETSTATIC, "v", "j", "Z");
        expect(attack, wandGate.size(), 1);
        AbstractInsnNode gateJump = next(wandGate.get(0));
        if (!(gateJump instanceof JumpInsnNode) || gateJump.getOpcode() != IFNE)
            throw new IllegalStateException("Unexpected original wand story gate");
        InsnList extraWand = new InsnList();
        extraWand.add(new FieldInsnNode(GETSTATIC, "v", "b", "Lq;"));
        extraWand.add(new FieldInsnNode(GETFIELD, "q", "g", "I"));
        extraWand.add(new JumpInsnNode(IFNE, ((JumpInsnNode)gateJump).label));
        attack.instructions.insertBefore(wandGate.get(0), extraWand);

        InsnList guard = new InsnList();
        LabelNode allowed = new LabelNode();
        guard.add(new VarInsnNode(ILOAD, 0));
        guard.add(helper("enabled", "(I)Z"));
        guard.add(new JumpInsnNode(IFNE, allowed));
        guard.add(new InsnNode(RETURN));
        guard.add(allowed);
        method(cls, "a", "(I)V").instructions.insert(guard);

        InsnList grantGuard = new InsnList();
        LabelNode grant = new LabelNode();
        grantGuard.add(new VarInsnNode(ILOAD, 0));
        grantGuard.add(new InsnNode(ICONST_1));
        grantGuard.add(new JumpInsnNode(IF_ICMPNE, grant));
        grantGuard.add(new VarInsnNode(ILOAD, 1));
        grantGuard.add(helper("enabled", "(I)Z"));
        grantGuard.add(new JumpInsnNode(IFNE, grant));
        grantGuard.add(new InsnNode(ICONST_0));
        grantGuard.add(new InsnNode(IRETURN));
        grantGuard.add(grant);
        method(cls, "a", "(IIIZ)Z").instructions.insert(grantGuard);

        MethodNode load = method(cls, "a", "(Ljava/io/DataInputStream;)Z");
        List<FieldInsnNode> flags = fields(load, PUTSTATIC, "v", "d", "I");
        List<FieldInsnNode> reservedFlags = fields(load, PUTSTATIC, "v", "e", "I");
        expect(load, flags.size(), 1);
        expect(load, reservedFlags.size(), 1);
        load.instructions.insertBefore(flags.get(0), helper("allowedSlots", "(I)I"));
        load.instructions.insertBefore(reservedFlags.get(0), helper("allowedSlots", "(I)I"));
        InsnList fallback = new InsnList();
        fallback.add(new FieldInsnNode(GETSTATIC, "v", "b", "Lq;"));
        fallback.add(new InsnNode(DUP));
        fallback.add(new FieldInsnNode(GETFIELD, "q", "g", "I"));
        fallback.add(new FieldInsnNode(GETSTATIC, "v", "d", "I"));
        fallback.add(helper("loadedSlot", "(II)I"));
        fallback.add(new FieldInsnNode(PUTFIELD, "q", "g", "I"));
        load.instructions.insert(flags.get(0), fallback);
    }

    private static void patchInput(ClassNode cls) {
        MethodNode input = method(cls, "a", "(I)Z");
        playerReads(input, null, null, null, "template", "template", "template", "template", "template",
            "template", "template", "template", "template", "template", "stats", "template");
    }

    private static void patchHud(ClassNode cls) {
        playerReads(method(cls, "k", "()V"), "stats", "template", "template", "template", "template");
        playerReads(method(cls, "d", "()V"), "template");
    }

    private static boolean patchCore(ClassNode cls) {
        switch (cls.name) {
            case "u": patchCombat(cls); return true;
            case "v": patchPlayer(cls); return true;
            case "q": patchDamage(cls); return true;
            case "a": patchInput(cls); return true;
            case "e": patchHud(cls); return true;
            default: return false;
        }
    }

    private static byte[] read(ZipFile jar, ZipEntry entry) throws Exception {
        if (entry == null) throw new IllegalArgumentException("Missing OE2 profile class");
        try (InputStream input = jar.getInputStream(entry); ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[4096];
            int amount;
            while ((amount = input.read(buffer)) != -1) output.write(buffer,0,amount);
            return output.toByteArray();
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) {
            text.append(Character.forDigit((value >>> 4) & 15, 16));
            text.append(Character.forDigit(value & 15, 16));
        }
        return text.toString();
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 2 || args.length > 3) throw new IllegalArgumentException("input.jar class-output [--core-only]");
        Path input = Paths.get(args[0]);
        Path destination = Paths.get(args[1]);
        Files.createDirectories(destination);
        Method presentation = args.length == 3 && args[2].equals("--core-only") ? null :
            Class.forName("ExtraWeaponPresentation").getMethod("patch", ClassNode.class);

        try (ZipFile jar = new ZipFile(input.toFile())) {
            for (String name : PROFILE.keySet()) {
                String entry = name + ".class";
                byte[] original = read(jar, jar.getEntry(entry));
                byte[] fingerprint = MessageDigest.getInstance("SHA-256").digest(original);
                if (!PROFILE.get(name).equals(hex(fingerprint)))
                    throw new IllegalArgumentException("Unsupported OE2 profile class " + entry);
                ClassReader reader = new ClassReader(original);
                ClassNode cls = new ClassNode();
                reader.accept(cls, ClassReader.SKIP_FRAMES);
                boolean changed = patchCore(cls);
                if (presentation != null) changed |= (Boolean)presentation.invoke(null, cls);
                if (!changed) continue;
                ClassWriter writer = new ClassWriter(reader, ClassWriter.COMPUTE_MAXS);
                cls.accept(writer);
                Files.write(destination.resolve(entry), writer.toByteArray());
                System.out.println("Patched " + entry);
            }
        }
    }
}
