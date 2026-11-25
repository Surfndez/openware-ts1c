//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.pcode.*;
import java.io.*;
import java.util.*;

public class SfrAccess extends GhidraScript {
    boolean isSfr(long o) { return (o >= 0x40000000L && o < 0x40010000L) || (o >= 0xE000E000L && o < 0xE000F000L); }
    String val(Varnode v) {
        if (v == null) return "?";
        if (v.isConstant()) return "0x" + Long.toHexString(v.getOffset());
        PcodeOp d = v.getDef();
        if (d == null) return "var";
        return d.getMnemonic();
    }
    public void run() throws Exception {
        String outdir = getScriptArgs()[0];
        DecompInterface di = new DecompInterface();
        di.setOptions(new DecompileOptions());
        di.openProgram(currentProgram);
        PrintWriter pr = new PrintWriter(new FileWriter(outdir + "/sfr_access.tsv"));
        PrintWriter pc = new PrintWriter(new FileWriter(outdir + "/decomp2.c"));
        FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
        while (it.hasNext()) {
            Function f = it.next();
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            pc.println("// ==== " + f.getName() + " @ " + f.getEntryPoint() + " callers=" + f.getCallingFunctions(monitor).size());
            if (r == null || !r.decompileCompleted()) { pc.println("// decompile failed"); continue; }
            pc.println(r.getDecompiledFunction().getC());
            HighFunction hf = r.getHighFunction();
            Iterator<PcodeOpAST> ops = hf.getPcodeOps();
            while (ops.hasNext()) {
                PcodeOpAST op = ops.next();
                String ia = op.getSeqnum().getTarget().toString();
                int opc = op.getOpcode();
                if (opc == PcodeOp.LOAD || opc == PcodeOp.STORE) {
                    Varnode p = op.getInput(1);
                    long a = -1;
                    if (p.isConstant()) a = p.getOffset();
                    else if (p.getDef() != null && (p.getDef().getOpcode() == PcodeOp.PTRSUB || p.getDef().getOpcode() == PcodeOp.INT_ADD || p.getDef().getOpcode() == PcodeOp.PTRADD)) {
                        PcodeOp d = p.getDef();
                        if (d.getInput(0).isConstant() && d.getInput(1).isConstant() && d.getOpcode() != PcodeOp.PTRADD) a = d.getInput(0).getOffset() + d.getInput(1).getOffset();
                    }
                    if (a >= 0 && isSfr(a)) {
                        int sz = opc == PcodeOp.LOAD ? op.getOutput().getSize() : op.getInput(2).getSize();
                        String v = opc == PcodeOp.STORE ? val(op.getInput(2)) : "";
                        pr.printf("%08x\t%d\t%s\t%s\t%s@%s\t%s\tptr\n", a, sz, opc == PcodeOp.LOAD ? "R" : "W", v, f.getName(), f.getEntryPoint(), ia);
                    }
                    continue;
                }
                Varnode out = op.getOutput();
                if (out != null && out.getAddress().isMemoryAddress() && isSfr(out.getOffset())) {
                    String v = "";
                    if (opc == PcodeOp.COPY) v = val(op.getInput(0));
                    else {
                        StringBuilder sb = new StringBuilder(op.getMnemonic());
                        for (int i = 0; i < op.getNumInputs(); i++) { Varnode in = op.getInput(i); sb.append(" "); if (in.isConstant()) sb.append("0x" + Long.toHexString(in.getOffset())); else if (in.getAddress().isMemoryAddress() && isSfr(in.getOffset())) sb.append("[" + Long.toHexString(in.getOffset()) + "]"); else sb.append(val(in)); }
                        v = sb.toString();
                    }
                    pr.printf("%08x\t%d\tW\t%s\t%s@%s\t%s\tdirect\n", out.getOffset(), out.getSize(), v, f.getName(), f.getEntryPoint(), ia);
                }
                for (int i = 0; i < op.getNumInputs(); i++) {
                    Varnode in = op.getInput(i);
                    if (in.getAddress().isMemoryAddress() && isSfr(in.getOffset()) && !in.isConstant()) {
                        String ctx = op.getMnemonic();
                        for (int j = 0; j < op.getNumInputs(); j++) { Varnode x = op.getInput(j); if (x.isConstant()) ctx += " 0x" + Long.toHexString(x.getOffset()); }
                        pr.printf("%08x\t%d\tR\t%s\t%s@%s\t%s\tdirect\n", in.getOffset(), in.getSize(), ctx, f.getName(), f.getEntryPoint(), ia);
                    }
                }
            }
        }
        pr.close(); pc.close();
    }
}
