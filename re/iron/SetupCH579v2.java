//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.util.*;

public class SetupCH579v2 extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        String regs = a[0], sram = a[1], libn = a[2];
        Memory mem = currentProgram.getMemory();
        byte[] ram = java.nio.file.Files.readAllBytes(new File(sram).toPath());
        MemoryBlock b = mem.createInitializedBlock("SRAM", toAddr(0x20000000L), new ByteArrayInputStream(ram), ram.length, monitor, false);
        b.setRead(true); b.setWrite(true); b.setExecute(false);
        String[][] blks = {{"SFR","40000000","10000"},{"PPB","E000E000","1000"},{"BOOT","0","4000"},{"DATAFLASH","3E800","800"},{"INFO","3F000","1000"}};
        for (String[] x : blks) {
            MemoryBlock m = mem.createUninitializedBlock(x[0], toAddr(Long.parseLong(x[1],16)), Long.parseLong(x[2],16), false);
            m.setRead(true); m.setWrite(true); m.setVolatile(x[0].equals("SFR") || x[0].equals("PPB"));
        }
        SymbolTable st = currentProgram.getSymbolTable();
        List<String[]> rows = new ArrayList<>();
        BufferedReader br = new BufferedReader(new FileReader(regs)); String line;
        while ((line = br.readLine()) != null) { String[] p = line.trim().split("\\s+"); if (p.length >= 3) rows.add(p); }
        // primary = widest (32-bit) name so decompiler shows R32_*; others secondary
        rows.sort((x, y) -> Integer.parseInt(y[1]) - Integer.parseInt(x[1]));
        HashSet<Long> seen = new HashSet<>();
        for (String[] p : rows) {
            long ad = Long.parseLong(p[0], 16);
            Symbol s = st.createLabel(toAddr(ad), p[2], SourceType.USER_DEFINED);
            if (!seen.contains(ad)) { s.setPrimary(); seen.add(ad); }
        }
        String[][] ppb = {{"E000E010","SYST_CSR"},{"E000E014","SYST_RVR"},{"E000E018","SYST_CVR"},{"E000E100","NVIC_ISER"},{"E000E180","NVIC_ICER"},{"E000E200","NVIC_ISPR"},{"E000E280","NVIC_ICPR"},{"E000E400","NVIC_IPR0"},{"E000ED04","SCB_ICSR"},{"E000ED0C","SCB_AIRCR"},{"E000ED10","SCB_SCR"},{"E000ED1C","SCB_SHPR2"},{"E000ED20","SCB_SHPR3"}};
        for (String[] p : ppb) st.createLabel(toAddr(Long.parseLong(p[0],16)), p[1], SourceType.USER_DEFINED);
        String[] vnames = {"_estack","Reset_Handler","NMI_Handler","HardFault_Handler","v4","v5","v6","v7","v8","v9","v10","SVC_Handler","v12","v13","PendSV_Handler","SysTick_Handler",
          "TMR0_IRQHandler","GPIO_IRQHandler","SLAVE_IRQHandler","SPI0_IRQHandler","BB_IRQHandler","LLE_IRQHandler","USB_IRQHandler","ETH_IRQHandler","TMR1_IRQHandler","TMR2_IRQHandler","UART0_IRQHandler","UART1_IRQHandler","RTC_IRQHandler","ADC_IRQHandler","SPI1_IRQHandler","LED_IRQHandler","TMR3_IRQHandler","UART2_IRQHandler","UART3_IRQHandler","WDOG_BAT_IRQHandler"};
        for (int i = 0; i < vnames.length; i++) {
            Address va = toAddr(0x4000 + 4 * i);
            int v = getInt(va);
            createDWord(va);
            if (i == 0 || v == 0) continue;
            Address fa = toAddr(v & ~1L);
            if ((v & ~1L) == 0x40b4) { st.createLabel(fa, "Default_Handler", SourceType.USER_DEFINED); }
            else st.createLabel(fa, vnames[i], SourceType.USER_DEFINED).setPrimary();
            disassemble(fa); createFunction(fa, null);
        }
        br = new BufferedReader(new FileReader(libn));
        int n = 0;
        while ((line = br.readLine()) != null) {
            String[] p = line.trim().split("\\s+"); if (p.length < 2) continue;
            Address fa = toAddr(Long.parseLong(p[0], 16));
            disassemble(fa);
            Function f = createFunction(fa, null);
            st.createLabel(fa, "lib_" + p[1], SourceType.USER_DEFINED).setPrimary();
            n++;
        }
        // known app entry points
        String[][] app = {{"184f0","main"},{"4840","__scatterload"},{"4886","__decompress1"},{"106f4","__scatterload_zeroinit"},{"f93c","SystemInit"},{"4090","__main"}};
        for (String[] p : app) { Address fa = toAddr(Long.parseLong(p[0],16)); disassemble(fa); createFunction(fa, null); st.createLabel(fa, p[1], SourceType.USER_DEFINED).setPrimary(); }
        println("lib names " + n);
    }
}
