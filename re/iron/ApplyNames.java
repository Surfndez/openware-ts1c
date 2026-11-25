//@category CH579
// names file: <hexaddr> <name> [| C prototype using the name]
import ghidra.app.script.GhidraScript;
import ghidra.app.util.parser.FunctionSignatureParser;
import ghidra.app.cmd.function.ApplyFunctionSignatureCmd;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.*;
import java.io.*;

public class ApplyNames extends GhidraScript {
    public void run() throws Exception {
        BufferedReader br = new BufferedReader(new FileReader(getScriptArgs()[0]));
        String line; int n = 0, s = 0;
        DataTypeManager dtm = currentProgram.getDataTypeManager();
        FunctionSignatureParser parser = new FunctionSignatureParser(dtm, null);
        while ((line = br.readLine()) != null) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            String proto = null;
            int bar = line.indexOf('|');
            if (bar >= 0) { proto = line.substring(bar + 1).trim(); line = line.substring(0, bar).trim(); }
            String[] p = line.split("\\s+");
            Address a = toAddr(Long.parseLong(p[0], 16));
            Function f = getFunctionAt(a);
            if (f == null) { disassemble(a); f = createFunction(a, null); }
            if (f == null) { println("no func at " + a); continue; }
            f.setName(p[1], SourceType.USER_DEFINED);
            n++;
            if (proto != null && !proto.isEmpty()) {
                try {
                    FunctionDefinitionDataType sig = parser.parse(f.getSignature(), proto);
                    ApplyFunctionSignatureCmd cmd = new ApplyFunctionSignatureCmd(a, sig, SourceType.USER_DEFINED);
                    if (cmd.applyTo(currentProgram, monitor)) s++; else println("sig fail " + a + " " + cmd.getStatusMsg());
                } catch (Exception e) { println("parse fail " + a + " " + proto + " : " + e); }
            }
        }
        println("named " + n + " sigs " + s);
    }
}
