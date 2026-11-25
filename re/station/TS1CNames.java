import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.*;
import java.io.*;

public class TS1CNames extends GhidraScript {
    public void run() throws Exception {
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        SymbolTable st = currentProgram.getSymbolTable();
        Listing lst = currentProgram.getListing();
        // fix PB_OUT label / data
        Address pbout = sp.getAddress(0x400010C8L);
        for (Symbol s : st.getSymbols(pbout)) if (s.getName().startsWith("R8_SLV")) s.delete();
        for (Symbol s : st.getSymbols(sp.getAddress(0x40001096L))) if (s.getName().startsWith("R8_SLV")) s.delete();
        for (Symbol s : st.getSymbols(pbout)) if (s.getName().equals("R32_PB_OUT")) s.setPrimary();
        lst.clearCodeUnits(pbout, pbout.add(3), false);
        lst.createData(pbout, DWordDataType.dataType);
        BufferedReader br = new BufferedReader(new FileReader(getScriptArgs()[0]));
        String line; int n = 0;
        while ((line = br.readLine()) != null) {
            line = line.trim(); if (line.isEmpty() || line.startsWith("#")) continue;
            String[] f = line.split("\t");
            Address a = sp.getAddress(Long.parseLong(f[0], 16));
            Function fn = getFunctionAt(a);
            if (fn == null) { disassemble(a); fn = createFunction(a, f[1]); }
            if (fn != null) { fn.setName(f[1], SourceType.USER_DEFINED); n++; }
            else println("no function at " + a);
        }
        println("renamed " + n);
    }
}
