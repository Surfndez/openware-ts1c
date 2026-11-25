//@category CH579
// args: file with lines "<funchex> <r0hex> <r1hex> <r2hex> <r3hex> [label]"; prints r0,r1 after return
import ghidra.app.script.GhidraScript;
import ghidra.app.emulator.EmulatorHelper;
import ghidra.program.model.address.*;
import java.io.*;
import java.math.BigInteger;
public class EmuCall extends GhidraScript {
    public void run() throws Exception {
        BufferedReader br = new BufferedReader(new FileReader(getScriptArgs()[0]));
        PrintWriter pw = new PrintWriter(new FileWriter(getScriptArgs()[1]));
        String line;
        while ((line = br.readLine()) != null) {
            line = line.trim(); if (line.isEmpty() || line.startsWith("#")) continue;
            String[] p = line.split("\\s+");
            EmulatorHelper emu = new EmulatorHelper(currentProgram);
            try {
                long ret = 0x0001FF00L; // unused flash area beyond image -> breakpoint
                emu.writeRegister("sp", 0x20007F00L);
                emu.writeRegister("lr", ret | 1);
                for (int i = 0; i < 4; i++) emu.writeRegister("r" + i, new BigInteger(p[1 + i], 16));
                emu.setBreakpoint(toAddr(ret));
                emu.writeRegister(emu.getPCRegister(), Long.parseLong(p[0], 16));
                int steps = 0;
                while (steps < 200000) {
                    long pcv = emu.getExecutionAddress().getOffset();
                    if (pcv == ret) break;
                    if (!emu.step(monitor)) break;
                    steps++;
                }
                String pc = emu.getExecutionAddress().toString();
                pw.printf("%s r0=%08x r1=%08x pc=%s %s\n", line, emu.readRegister("r0").longValue(), emu.readRegister("r1").longValue(), pc, emu.getLastError() == null ? "" : emu.getLastError());
            } catch (Exception e) { pw.println(line + " ERR " + e); }
            emu.dispose();
        }
        pw.close();
    }
}
