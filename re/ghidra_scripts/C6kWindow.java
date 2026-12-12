// Disassemble windows around addresses, starting on fetch-packet boundaries.
// Args: out_file  before_bytes(hex)  count  addr1 [addr2 ...]
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Instruction;
import java.io.*;

public class C6kWindow extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        long before = Long.parseLong(a[1], 16);
        int count = Integer.parseInt(a[2]);
        for (int i = 3; i < a.length; i++) {
            long target = Long.parseLong(a[i], 16);
            long start = (target & ~0x1FL) - before;
            Address at = toAddr(start);
            out.println("\n===== window around " + a[i] + " (from " + at + ") =====");
            for (int n = 0; n < count; n++) {
                Instruction ins = getInstructionAt(at);
                if (ins == null) {
                    new DisassembleCommand(at, null, false).applyTo(currentProgram, monitor);
                    ins = getInstructionAt(at);
                }
                String mark = (at.getOffset() == target) ? "  <=====" : "";
                if (ins == null) { out.println(at + ":  ??" + mark); at = at.add(4); }
                else { out.println(at + ":  " + ins + mark); at = at.add(ins.getLength()); }
            }
        }
        out.close();
        println("window written");
    }
}
