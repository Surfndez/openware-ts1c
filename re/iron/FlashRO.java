//@category CH579
import ghidra.app.script.GhidraScript;
import ghidra.program.model.mem.*;
public class FlashRO extends GhidraScript {
    public void run() throws Exception {
        MemoryBlock b = currentProgram.getMemory().getBlock(toAddr(0x4000));
        b.setWrite(false); b.setExecute(true); b.setName("FLASH");
        println("flash block " + b.getStart() + "-" + b.getEnd() + " write=" + b.isWrite());
    }
}
