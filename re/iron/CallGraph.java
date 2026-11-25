//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import java.io.*;
public class CallGraph extends GhidraScript {
    public void run() throws Exception {
        PrintWriter pw = new PrintWriter(new FileWriter(getScriptArgs()[0] + "/callgraph.txt"));
        PrintWriter pr = new PrintWriter(new FileWriter(getScriptArgs()[0] + "/ramrefs.txt"));
        FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
        while (it.hasNext()) {
            Function f = it.next();
            for (Function c : f.getCalledFunctions(monitor)) pw.printf("%s %s -> %s %s\n", f.getEntryPoint(), f.getName(), c.getEntryPoint(), c.getName());
        }
        pw.close();
        ReferenceManager rm = currentProgram.getReferenceManager();
        AddressSet ram = new AddressSet(toAddr(0x20000000L), toAddr(0x20007fffL));
        AddressIterator ai = rm.getReferenceDestinationIterator(ram, true);
        while (ai.hasNext()) {
            Address a = ai.next();
            ReferenceIterator ri = rm.getReferencesTo(a);
            while (ri.hasNext()) {
                Reference r = ri.next();
                Function f = getFunctionContaining(r.getFromAddress());
                pr.printf("%s %s %s %s\n", a, r.getReferenceType(), r.getFromAddress(), f == null ? "-" : f.getName());
            }
        }
        pr.close();
    }
}
