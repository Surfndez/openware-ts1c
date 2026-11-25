// Pre-analysis setup for TS1C bootloader at base 0
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.*;
import java.io.*;
import java.util.*;

public class BootSetup extends GhidraScript {
    public void run() throws Exception {
        String csv = getScriptArgs()[0];
        Memory mem = currentProgram.getMemory();
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        if (mem.getBlock(sp.getAddress(0x20000000L)) == null) {
            MemoryBlock b = mem.createInitializedBlock("SRAM", sp.getAddress(0x20000000L), new java.io.FileInputStream(getScriptArgs()[1]), 0x8000, monitor, false);
            b.setRead(true); b.setWrite(true); b.setExecute(false);
        }
        if (mem.getBlock(sp.getAddress(0x40000000L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("SFR", sp.getAddress(0x40000000L), 0x10000, false);
            b.setRead(true); b.setWrite(true); b.setVolatile(true); b.setExecute(false);
        }
        if (mem.getBlock(sp.getAddress(0xE000E000L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("PPB_SCS", sp.getAddress(0xE000E000L), 0x1000, false);
            b.setRead(true); b.setWrite(true); b.setVolatile(true);
        }
        if (mem.getBlock(sp.getAddress(0x4000L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("APPFLASH", sp.getAddress(0x4000L), 0x3C000, false);
            b.setRead(true); b.setExecute(true);
        }
        if (mem.getBlock(sp.getAddress(0x40000L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("INFOFLASH", sp.getAddress(0x40000L), 0x1000, false);
            b.setRead(true);
        }
        SymbolTable st = currentProgram.getSymbolTable();
        Listing lst = currentProgram.getListing();
        BufferedReader br = new BufferedReader(new FileReader(csv));
        String line; Set<Long> done = new HashSet<>();
        while ((line = br.readLine()) != null) {
            String[] f = line.split(",", 4);
            long a = Long.parseLong(f[0], 16);
            Address ad = sp.getAddress(a);
            boolean primary = !done.contains(a);
            Symbol s = st.createLabel(ad, f[1], SourceType.USER_DEFINED);
            if (primary) { s.setPrimary(); done.add(a);
                int sz = Integer.parseInt(f[2]);
                DataType dt = sz == 1 ? ByteDataType.dataType : sz == 2 ? WordDataType.dataType : DWordDataType.dataType;
                try { lst.createData(ad, dt); } catch (Exception e) {}
            }
        }
        String[][] ppb = {{"E000E010","SYST_CSR"},{"E000E014","SYST_RVR"},{"E000E018","SYST_CVR"},{"E000E100","NVIC_ISER"},{"E000E180","NVIC_ICER"},{"E000E200","NVIC_ISPR"},{"E000E280","NVIC_ICPR"},{"E000E400","NVIC_IPR0"},{"E000ED04","SCB_ICSR"},{"E000ED0C","SCB_AIRCR"},{"E000ED10","SCB_SCR"},{"E000ED1C","SCB_SHPR2"},{"E000ED20","SCB_SHPR3"}};
        for (String[] p : ppb) st.createLabel(sp.getAddress(Long.parseLong(p[0],16)), p[1], SourceType.USER_DEFINED);
        Address vb = sp.getAddress(0);
        for (int i = 0; i < 36; i++) {
            Address va = vb.add(i*4);
            try { lst.createData(va, PointerDataType.dataType); } catch (Exception e) {}
        }
        Address r = sp.getAddress(0xB8);
        st.createLabel(r, "Reset_Handler", SourceType.USER_DEFINED).setPrimary();
        disassemble(r); createFunction(r, "Reset_Handler");
        Address t = sp.getAddress(0xA4);
        st.createLabel(t, "VectorTrampoline", SourceType.USER_DEFINED).setPrimary();
        disassemble(t); createFunction(t, "VectorTrampoline");
        Address m = sp.getAddress(0x28E8);
        disassemble(m); createFunction(m, "main");
        Address sl = sp.getAddress(0x568);
        disassemble(sl); createFunction(sl, "__scatterload");
    }
}
