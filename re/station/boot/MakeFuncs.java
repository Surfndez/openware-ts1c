import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;

public class MakeFuncs extends GhidraScript {
    public void run() throws Exception {
        Memory mem = currentProgram.getMemory();
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        long[] extra = {0x2F4L, 0x878L};
        for (long e : extra) { Address a = sp.getAddress(e); disassemble(a); if (getFunctionAt(a)==null) createFunction(a, null); }
        int made = 0;
        for (long off = 0xD4; off < 0x2A40; off += 2) {
            Address a = sp.getAddress(off);
            int hw = mem.getShort(a) & 0xffff;
            if ((hw & 0xff00) != 0xb500) continue;
            if (getFunctionContaining(a) != null) continue;
            Data d = getDataContaining(a);
            if (d != null && d.isDefined() && !(d.getDataType() instanceof ghidra.program.model.data.Undefined)) { continue; }
            disassemble(a);
            Function f = createFunction(a, null);
            if (f != null) { made++; println(String.format("made %08x", off)); }
        }
        println("made " + made);
        analyzeChanges(currentProgram);
    }
}
