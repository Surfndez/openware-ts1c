//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.mem.*;
import java.io.*;

public class ExportAll extends GhidraScript {
    public void run() throws Exception {
        String outdir = getScriptArgs()[0];
        DecompInterface di = new DecompInterface();
        DecompileOptions opt = new DecompileOptions();
        di.setOptions(opt);
        di.openProgram(currentProgram);
        PrintWriter pc = new PrintWriter(new FileWriter(outdir + "/decomp.c"));
        PrintWriter pf = new PrintWriter(new FileWriter(outdir + "/functions.txt"));
        FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
        int n = 0;
        while (it.hasNext()) {
            Function f = it.next();
            int calls = f.getCallingFunctions(monitor).size();
            pf.printf("%s %s size=%d callers=%d callees=%d\n", f.getEntryPoint(), f.getName(), f.getBody().getNumAddresses(), calls, f.getCalledFunctions(monitor).size());
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            pc.println("// ==== " + f.getName() + " @ " + f.getEntryPoint() + " callers=" + calls);
            if (r != null && r.decompileCompleted()) pc.println(r.getDecompiledFunction().getC());
            else pc.println("// decompile failed");
            n++;
        }
        pc.close(); pf.close();
        // SFR references
        PrintWriter pr = new PrintWriter(new FileWriter(outdir + "/sfr_refs.txt"));
        ReferenceManager rm = currentProgram.getReferenceManager();
        MemoryBlock[] blocks = currentProgram.getMemory().getBlocks();
        for (MemoryBlock b : blocks) {
            if (!(b.getName().equals("SFR") || b.getName().equals("PPB") || b.getName().equals("DATAFLASH") || b.getName().equals("INFO") || b.getName().equals("BOOT"))) continue;
            AddressIterator ai = rm.getReferenceDestinationIterator(new AddressSet(b.getStart(), b.getEnd()), true);
            while (ai.hasNext()) {
                Address a = ai.next();
                Symbol s = currentProgram.getSymbolTable().getPrimarySymbol(a);
                String nm = s == null ? "?" : s.getName();
                ReferenceIterator ri = rm.getReferencesTo(a);
                while (ri.hasNext()) {
                    Reference ref = ri.next();
                    Function f = getFunctionContaining(ref.getFromAddress());
                    pr.printf("%s %s <- %s %s in %s\n", a, nm, ref.getFromAddress(), ref.getReferenceType(), f == null ? "-" : f.getName() + "@" + f.getEntryPoint());
                }
            }
        }
        pr.close();
        println("functions: " + n);
    }
}
