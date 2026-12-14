import java.util.ArrayList;
import java.util.List;
import jdk.internal.org.objectweb.asm.Opcodes;
import jdk.internal.org.objectweb.asm.tree.AbstractInsnNode;
import jdk.internal.org.objectweb.asm.tree.ClassNode;
import jdk.internal.org.objectweb.asm.tree.FieldInsnNode;
import jdk.internal.org.objectweb.asm.tree.InsnList;
import jdk.internal.org.objectweb.asm.tree.InsnNode;
import jdk.internal.org.objectweb.asm.tree.IntInsnNode;
import jdk.internal.org.objectweb.asm.tree.JumpInsnNode;
import jdk.internal.org.objectweb.asm.tree.LabelNode;
import jdk.internal.org.objectweb.asm.tree.LookupSwitchInsnNode;
import jdk.internal.org.objectweb.asm.tree.MethodInsnNode;
import jdk.internal.org.objectweb.asm.tree.MethodNode;
import jdk.internal.org.objectweb.asm.tree.TypeInsnNode;
import jdk.internal.org.objectweb.asm.tree.VarInsnNode;

/** Presentation and native world pickups for the v481 renderer and entity classes. */
public final class ExtraWeaponPresentation implements Opcodes {
    private static final String CONFIG = "OeExtraWeapons";
    private static final String PRESENTATION = "OeExtraWeaponPresentation";
    private static final String RUNTIME_PICKUP = "oeExtraPickup";
    private static final String RUNTIME_DEFINITION = "oeExtraDefinition";
    private static final String PICKUP_SIGNATURE = "(Lg;III)Lg;";

    private ExtraWeaponPresentation() {}

    public static boolean patch(ClassNode node) {
        switch (node.name) {
            case "a": patchNames(node); return true;
            case "l": patchWorld(node); return true;
            case "p": patchDefinition(node); return true;
            case "r": patchInventoryMenu(node); return true;
            case "s": patchPickup(node); return true;
            case "u": patchDrawing(node); return true;
            default: return false;
        }
    }

    private static MethodNode method(ClassNode node, String name, String descriptor) {
        for (MethodNode method : node.methods)
            if (name.equals(method.name) && descriptor.equals(method.desc)) return method;
        throw new IllegalArgumentException("Unrecognized v481 class " + node.name + "." + name + descriptor);
    }

    private static AbstractInsnNode next(AbstractInsnNode instruction) {
        if (instruction == null) return null;
        do {
            instruction = instruction.getNext();
        } while (instruction != null && instruction.getOpcode() < 0);
        return instruction;
    }

    private static AbstractInsnNode previous(AbstractInsnNode instruction) {
        if (instruction == null) return null;
        do {
            instruction = instruction.getPrevious();
        } while (instruction != null && instruction.getOpcode() < 0);
        return instruction;
    }

    private static boolean callIs(AbstractInsnNode instruction, String owner, String name, String descriptor) {
        if (!(instruction instanceof MethodInsnNode)) return false;
        MethodInsnNode method = (MethodInsnNode) instruction;
        return owner.equals(method.owner) && name.equals(method.name) && descriptor.equals(method.desc);
    }

    private static boolean fieldIs(AbstractInsnNode instruction, String owner, String name, String descriptor) {
        if (!(instruction instanceof FieldInsnNode)) return false;
        FieldInsnNode field = (FieldInsnNode) instruction;
        return owner.equals(field.owner) && name.equals(field.name) && descriptor.equals(field.desc);
    }

    private static boolean number(AbstractInsnNode instruction, int value) {
        if (instruction instanceof IntInsnNode)
            return ((IntInsnNode) instruction).operand == value;
        return instruction != null && value >= -1 && value <= 5 && instruction.getOpcode() == ICONST_0 + value;
    }

    private static boolean load(AbstractInsnNode instruction, int slot) {
        return instruction instanceof VarInsnNode && instruction.getOpcode() == ILOAD &&
            ((VarInsnNode) instruction).var == slot;
    }

    private static MethodInsnNode call(String owner, String method, String descriptor) {
        return new MethodInsnNode(INVOKESTATIC, owner, method, descriptor, false);
    }

    private static void require(boolean condition, String component) {
        if (!condition) throw new IllegalArgumentException("Unrecognized v481 weapon " + component + " instructions");
    }

    private static void patchNames(ClassNode node) {
        MethodNode method = method(node, "a", "(SSLjava/lang/StringBuffer;)V");
        LabelNode stock = new LabelNode();
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ILOAD, 0));
        code.add(new VarInsnNode(ILOAD, 1));
        code.add(new VarInsnNode(ALOAD, 2));
        code.add(call(PRESENTATION, "appendName", "(IILjava/lang/StringBuffer;)Z"));
        code.add(new JumpInsnNode(IFEQ, stock));
        code.add(new InsnNode(RETURN));
        code.add(stock);
        method.instructions.insert(code);
    }

    private static void patchWorld(ClassNode node) {
        MethodNode world = method(node, "a", "()V");
        AbstractInsnNode marker = null;
        for (AbstractInsnNode instruction : world.instructions.toArray()) {
            if (!callIs(instruction, "p", "a", "(I)Lg;") || !load(previous(instruction), 10)) continue;
            require(marker == null, "sprite entity resolver");
            marker = instruction;
        }
        require(marker != null, "sprite entity resolver");
        InsnList pickup = new InsnList();
        pickup.add(new FieldInsnNode(GETSTATIC, "a", "J", "I"));
        pickup.add(new VarInsnNode(ILOAD, 0));
        pickup.add(new VarInsnNode(ILOAD, 10));
        pickup.add(call("p", RUNTIME_PICKUP, PICKUP_SIGNATURE));
        world.instructions.insert(marker, pickup);
    }

    private static void setByte(InsnList code, String field, int value) {
        code.add(new VarInsnNode(ALOAD, 2));
        code.add(new InsnNode(ICONST_0 + value));
        code.add(new FieldInsnNode(PUTFIELD, "g", field, "B"));
    }

    private static void setIndex(InsnList code, String field, String descriptor, int local) {
        code.add(new VarInsnNode(ALOAD, 2));
        code.add(new VarInsnNode(ILOAD, local));
        code.add(new FieldInsnNode(PUTFIELD, "g", field, descriptor));
    }

    private static void patchDefinition(ClassNode node) {
        MethodNode stock = method(node, "a", "(III)Lg;");
        LabelNode nativeSelect = new LabelNode();
        InsnList code = new InsnList();
        code.add(new VarInsnNode(ILOAD, 0));
        code.add(new IntInsnNode(BIPUSH, 6));
        code.add(new JumpInsnNode(IF_ICMPNE, nativeSelect));
        code.add(new VarInsnNode(ILOAD, 1));
        code.add(new InsnNode(ICONST_1));
        code.add(new JumpInsnNode(IF_ICMPNE, nativeSelect));
        code.add(new VarInsnNode(ILOAD, 2));
        code.add(call(CONFIG, "extra", "(I)Z"));
        code.add(new JumpInsnNode(IFEQ, nativeSelect));
        code.add(new VarInsnNode(ILOAD, 2));
        code.add(call(CONFIG, "enabled", "(I)Z"));
        code.add(new JumpInsnNode(IFEQ, nativeSelect));
        code.add(new VarInsnNode(ILOAD, 2));
        code.add(new InsnNode(ICONST_0));
        code.add(call("p", RUNTIME_DEFINITION, "(II)Lg;"));
        code.add(new InsnNode(ARETURN));
        code.add(nativeSelect);
        stock.instructions.insert(code);

        MethodNode pickup = new MethodNode(ACC_PUBLIC | ACC_STATIC, RUNTIME_PICKUP, PICKUP_SIGNATURE, null, null);
        LabelNode extra = new LabelNode();
        pickup.instructions.add(new VarInsnNode(ILOAD, 1));
        pickup.instructions.add(new VarInsnNode(ILOAD, 2));
        pickup.instructions.add(call(PRESENTATION, "weaponAt", "(II)I"));
        pickup.instructions.add(new VarInsnNode(ISTORE, 4));
        pickup.instructions.add(new VarInsnNode(ILOAD, 4));
        pickup.instructions.add(new JumpInsnNode(IFGE, extra));
        pickup.instructions.add(new VarInsnNode(ALOAD, 0));
        pickup.instructions.add(new InsnNode(ARETURN));
        pickup.instructions.add(extra);
        pickup.instructions.add(new VarInsnNode(ILOAD, 4));
        pickup.instructions.add(new VarInsnNode(ILOAD, 3));
        pickup.instructions.add(call("p", RUNTIME_DEFINITION, "(II)Lg;"));
        pickup.instructions.add(new InsnNode(ARETURN));
        node.methods.add(pickup);

        MethodNode definition = new MethodNode(ACC_PRIVATE | ACC_STATIC, RUNTIME_DEFINITION, "(II)Lg;", null, null);
        InsnList fields = definition.instructions;
        fields.add(new TypeInsnNode(NEW, "g"));
        fields.add(new InsnNode(DUP));
        fields.add(new MethodInsnNode(INVOKESPECIAL, "g", "<init>", "()V", false));
        fields.add(new VarInsnNode(ASTORE, 2));
        fields.add(new VarInsnNode(ALOAD, 2));
        fields.add(new IntInsnNode(BIPUSH, 6));
        fields.add(new FieldInsnNode(PUTFIELD, "g", "a", "B"));
        setByte(fields, "b", 1);
        setIndex(fields, "c", "B", 0);
        setIndex(fields, "a", "S", 1);
        fields.add(new VarInsnNode(ILOAD, 0));
        fields.add(call(PRESENTATION, "nameIndex", "(I)I"));
        fields.add(new VarInsnNode(ISTORE, 3));
        for (String field : new String[]{"b", "c", "d"}) setIndex(fields, field, "S", 3);
        fields.add(new VarInsnNode(ALOAD, 2));
        fields.add(new InsnNode(ARETURN));
        node.methods.add(definition);
    }

    private static void patchInventoryMenu(ClassNode node) {
        MethodNode menu = method(node, "a", "(I)V");
        LookupSwitchInsnNode tabs = null;
        for (AbstractInsnNode instruction : menu.instructions.toArray()) {
            if (instruction instanceof LookupSwitchInsnNode &&
                ((LookupSwitchInsnNode) instruction).keys.contains(Integer.valueOf(501))) {
                tabs = (LookupSwitchInsnNode) instruction;
                break;
            }
        }
        require(tabs != null, "inventory menu dispatch");
        AbstractInsnNode begin = tabs.labels.get(tabs.keys.indexOf(Integer.valueOf(501)));
        AbstractInsnNode end = tabs.labels.get(tabs.keys.indexOf(Integer.valueOf(502)));
        int loopSize = 0;
        int ammoStat = 0;
        for (AbstractInsnNode instruction = begin; instruction != null && instruction != end;
             instruction = instruction.getNext()) {
            if (number(instruction, 11) && next(instruction).getOpcode() == IF_ICMPGE) {
                ((IntInsnNode) instruction).operand = 15;
                loopSize++;
            }
            if (number(instruction, 10) && next(instruction).getOpcode() == IMUL &&
                previous(instruction).getOpcode() == ILOAD) {
                menu.instructions.insertBefore(instruction, call(CONFIG, "stats", "(I)I"));
                ammoStat++;
            }
        }
        require(loopSize == 1 && ammoStat == 1, "inventory menu");
    }

    private static void patchPickup(ClassNode node) {
        MethodNode pickup = method(node, "a", "()Z");
        AbstractInsnNode stat = null;
        AbstractInsnNode ammo = null;
        for (AbstractInsnNode instruction : pickup.instructions.toArray()) {
            if (!fieldIs(instruction, "g", "c", "B")) continue;
            AbstractInsnNode after = next(instruction);
            if (number(after, 10) && next(after).getOpcode() == IMUL) stat = instruction;
            if (number(after, 0) && callIs(next(after), "v", "a", "(IIIZ)Z") &&
                stat != null) {
                ammo = instruction;
                break;
            }
        }
        require(stat != null && ammo != null, "native weapon pickup");
        pickup.instructions.insert(stat, call(CONFIG, "stats", "(I)I"));
        InsnList quantity = new InsnList();
        quantity.add(new FieldInsnNode(GETSTATIC, "u", "a", "[B"));
        quantity.add(new VarInsnNode(ILOAD, 2));
        quantity.add(new IntInsnNode(BIPUSH, 6));
        quantity.add(new InsnNode(IADD));
        quantity.add(new InsnNode(BALOAD));
        quantity.add(call(PRESENTATION, "pickupAmmo", "(II)I"));
        pickup.instructions.insert(ammo, quantity);
        patchPickupReload(node);
    }

    private static void patchPickupReload(ClassNode node) {
        MethodNode reload = method(node, "e", "(I)V");
        AbstractInsnNode wallSwitch = null;
        for (AbstractInsnNode instruction : reload.instructions.toArray()) {
            if (!fieldIs(instruction, "k", "a", "[I") || !load(next(instruction), 3)) continue;
            AbstractInsnNode branch = previous(instruction);
            AbstractInsnNode visible = previous(branch);
            AbstractInsnNode compare = previous(visible);
            if (branch == null || branch.getOpcode() != IFEQ || !load(visible, 2) ||
                compare == null || compare.getOpcode() != IF_ICMPNE || !number(previous(compare), 1) ||
                !fieldIs(previous(previous(compare)), "g", "b", "B")) continue;
            require(wallSwitch == null, "pickup wall flags on reload");
            wallSwitch = visible;
        }
        require(wallSwitch != null, "pickup wall flags on reload");

        // Entity relinking above this point is required for both loose and wall pickups.
        // Only the latter have a line whose wall flags can be updated.
        LabelNode wallPickup = new LabelNode();
        InsnList guard = new InsnList();
        guard.add(new VarInsnNode(ILOAD, 3));
        guard.add(new JumpInsnNode(IFGE, wallPickup));
        guard.add(new VarInsnNode(ALOAD, 0));
        guard.add(new FieldInsnNode(GETFIELD, "s", "a", "Lg;"));
        guard.add(new FieldInsnNode(GETFIELD, "g", "a", "B"));
        guard.add(new IntInsnNode(BIPUSH, 6));
        guard.add(new JumpInsnNode(IF_ICMPNE, wallPickup));
        guard.add(new VarInsnNode(ALOAD, 0));
        guard.add(new FieldInsnNode(GETFIELD, "s", "a", "Lg;"));
        guard.add(new FieldInsnNode(GETFIELD, "g", "c", "B"));
        guard.add(call(CONFIG, "extra", "(I)Z"));
        guard.add(new JumpInsnNode(IFEQ, wallPickup));
        guard.add(new InsnNode(RETURN));
        guard.add(wallPickup);
        reload.instructions.insertBefore(wallSwitch, guard);
    }

    private static void patchDrawing(ClassNode node) {
        MethodNode draw = method(node, "a", "(II)V");
        List<AbstractInsnNode> templates = new ArrayList<>();
        List<AbstractInsnNode> offsets = new ArrayList<>();
        for (AbstractInsnNode instruction : draw.instructions.toArray()) {
            if (fieldIs(instruction, "q", "g", "I")) templates.add(instruction);
            if (load(instruction, 6) && number(next(instruction), 10) &&
                next(next(instruction)).getOpcode() == IMUL) offsets.add(instruction);
        }
        require(templates.size() == 4 && offsets.size() == 3, "first-person weapon drawing");
        for (AbstractInsnNode instruction : templates)
            draw.instructions.insert(instruction, call(CONFIG, "template", "(I)I"));
        for (AbstractInsnNode instruction : offsets) {
            InsnList row = new InsnList();
            row.add(new FieldInsnNode(GETSTATIC, "v", "b", "Lq;"));
            row.add(new FieldInsnNode(GETFIELD, "q", "g", "I"));
            row.add(call(CONFIG, "stats", "(I)I"));
            draw.instructions.insertBefore(instruction, row);
            draw.instructions.remove(instruction);
        }
    }
}
