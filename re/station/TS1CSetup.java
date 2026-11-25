// Pre-analysis setup: memory blocks, SFR labels, vector table entries
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.*;
import java.io.*;
import java.util.*;

public class TS1CSetup extends GhidraScript {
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
        // DataFlash / boot regions as uninitialized so refs resolve
        if (mem.getBlock(sp.getAddress(0x3E800L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("DATAFLASH", sp.getAddress(0x3E800L), 0x800, false);
            b.setRead(true); b.setWrite(false);
        }
        if (mem.getBlock(sp.getAddress(0x0L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("BOOTLOADER", sp.getAddress(0x0L), 0x4000, false);
            b.setRead(true); b.setExecute(true);
        }
        if (mem.getBlock(sp.getAddress(0x40000L)) == null) {
            MemoryBlock b = mem.createUninitializedBlock("INFOFLASH", sp.getAddress(0x40000L), 0x1000, false);
            b.setRead(true);
        }
        for (MemoryBlock mb : mem.getBlocks()) { if (mb.isInitialized() && mb.getStart().getOffset()==0x4000L) { mb.setWrite(false); mb.setName("FLASH_APP"); } }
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
        // NVIC / SysTick
        String[][] ppb = {{"E000E010","SYST_CSR"},{"E000E014","SYST_RVR"},{"E000E018","SYST_CVR"},{"E000E100","NVIC_ISER"},{"E000E180","NVIC_ICER"},{"E000E200","NVIC_ISPR"},{"E000E280","NVIC_ICPR"},{"E000E400","NVIC_IPR0"},{"E000ED04","SCB_ICSR"},{"E000ED0C","SCB_AIRCR"},{"E000ED10","SCB_SCR"},{"E000ED1C","SCB_SHPR2"},{"E000ED20","SCB_SHPR3"}};
        for (String[] p : ppb) st.createLabel(sp.getAddress(Long.parseLong(p[0],16)), p[1], SourceType.USER_DEFINED);
        // Vector table
        String[] exc = {"_initial_sp","Reset_Handler","NMI_Handler","HardFault_Handler","r4","r5","r6","r7","r8","r9","r10","SVC_Handler","r12","r13","PendSV_Handler","SysTick_Handler"};
        String[] irq = {"TMR0","GPIO","SLAVE","SPI0","BLEB","BLEL","USB","ETH","TMR1","TMR2","UART0","UART1","RTC","ADC","SPI1","LED","TMR3","UART2","UART3","WDOG_BAT"};
        Address vb = sp.getAddress(0x4000);
        for (int i = 0; i < 36; i++) {
            Address va = vb.add(i*4);
            try { lst.createData(va, PointerDataType.dataType); } catch (Exception e) {}
            if (i == 0) continue;
            long v = mem.getInt(va) & 0xffffffffL;
            if (v == 0) continue;
            String nm = i < 16 ? exc[i] : (irq[i-16] + "_IRQHandler");
            Address t = sp.getAddress(v & ~1L);
            if (mem.getBlock(t) == null || !mem.getBlock(t).isInitialized()) continue;
            Symbol ex = st.getPrimarySymbol(t);
            if (ex != null && ex.getSource() == SourceType.USER_DEFINED) {
                st.createLabel(t, nm, SourceType.USER_DEFINED);
            } else st.createLabel(t, nm, SourceType.USER_DEFINED).setPrimary();
            disassemble(t);
            if (getFunctionAt(t) == null) createFunction(t, null);
            println(String.format("vec %d %s -> %08x", i, nm, v));
        }
    }
}
