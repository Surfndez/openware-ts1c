// Pre-analysis setup for CH579 app image at 0x4000
//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.*;
import java.io.*;

public class SetupCH579 extends GhidraScript {
    void mkblock(String name, long start, long len, boolean vol) throws Exception {
        Memory mem = currentProgram.getMemory();
        Address a = toAddr(start);
        if (mem.getBlock(a) != null) return;
        MemoryBlock b = mem.createUninitializedBlock(name, a, len, false);
        b.setRead(true); b.setWrite(true); b.setExecute(false); b.setVolatile(vol);
    }
    public void run() throws Exception {
        String regs = getScriptArgs().length > 0 ? getScriptArgs()[0] : null;
        mkblock("SRAM", 0x20000000L, 0x8000, false);
        mkblock("SFR", 0x40000000L, 0x10000, true);
        mkblock("PPB", 0xE000E000L, 0x1000, true);
        mkblock("BOOT", 0x0L, 0x4000, false);
        mkblock("DATAFLASH", 0x3E800L, 0x800, false);
        mkblock("INFO", 0x3F000L, 0x1000, false);
        SymbolTable st = currentProgram.getSymbolTable();
        if (regs != null) {
            BufferedReader br = new BufferedReader(new FileReader(regs));
            String line; int n = 0;
            java.util.HashSet<Long> seen = new java.util.HashSet<>();
            java.util.List<String[]> rows = new java.util.ArrayList<>();
            while ((line = br.readLine()) != null) {
                String[] p = line.trim().split("\\s+");
                if (p.length < 3) continue; rows.add(p);
            }
            // prefer narrowest width as primary
            rows.sort((x, y) -> Integer.parseInt(x[1]) - Integer.parseInt(y[1]));
            for (String[] p : rows) {
                long addr = Long.parseLong(p[0], 16);
                Address a = toAddr(addr);
                Symbol s = st.createLabel(a, p[2], SourceType.USER_DEFINED);
                if (!seen.contains(addr)) { s.setPrimary(); seen.add(addr); }
                n++;
            }
            println("labels: " + n);
        }
        // Core peripherals
        String[][] ppb = {{"E000E010","SYST_CSR"},{"E000E014","SYST_RVR"},{"E000E018","SYST_CVR"},{"E000E100","NVIC_ISER"},{"E000E180","NVIC_ICER"},{"E000E200","NVIC_ISPR"},{"E000E280","NVIC_ICPR"},{"E000E400","NVIC_IPR0"},{"E000ED04","SCB_ICSR"},{"E000ED0C","SCB_AIRCR"},{"E000ED10","SCB_SCR"},{"E000ED20","SCB_SHPR3"}};
        for (String[] p : ppb) st.createLabel(toAddr(Long.parseLong(p[0],16)), p[1], SourceType.USER_DEFINED);
        // Vector table
        String[] vnames = {"_estack","Reset_Handler","NMI_Handler","HardFault_Handler","v4","v5","v6","v7","v8","v9","v10","SVC_Handler","v12","v13","PendSV_Handler","SysTick_Handler",
          "TMR0_IRQHandler","GPIO_IRQHandler","SLAVE_IRQHandler","SPI0_IRQHandler","BB_IRQHandler","LLE_IRQHandler","USB_IRQHandler","ETH_IRQHandler","TMR1_IRQHandler","TMR2_IRQHandler","UART0_IRQHandler","UART1_IRQHandler","RTC_IRQHandler","ADC_IRQHandler","SPI1_IRQHandler","LED_IRQHandler","TMR3_IRQHandler","UART2_IRQHandler","UART3_IRQHandler","WDOG_BAT_IRQHandler"};
        Listing lst = currentProgram.getListing();
        for (int i = 0; i < vnames.length; i++) {
            Address va = toAddr(0x4000 + 4 * i);
            int v = getInt(va);
            try { createDWord(va); } catch (Exception e) {}
            if (i == 0 || v == 0) continue;
            Address fa = toAddr((v & ~1L));
            if (!currentProgram.getMemory().contains(fa)) { println("vec " + vnames[i] + " -> " + Integer.toHexString(v) + " outside"); continue; }
            Symbol[] ex = st.getSymbols(fa);
            boolean named = false;
            for (Symbol s : ex) if (s.getSource() == SourceType.USER_DEFINED) named = true;
            String nm = vnames[i];
            if (named) { st.createLabel(fa, nm, SourceType.USER_DEFINED); }
            else st.createLabel(fa, nm, SourceType.USER_DEFINED).setPrimary();
            // set thumb
            try {
                ghidra.program.model.lang.Register tmode = currentProgram.getRegister("TMode");
                currentProgram.getProgramContext().setValue(tmode, fa, fa, java.math.BigInteger.ONE);
            } catch (Exception e) { println("tmode err " + e); }
            disassemble(fa);
            createFunction(fa, null);
            println("vec " + vnames[i] + " -> " + fa);
        }
    }
}
