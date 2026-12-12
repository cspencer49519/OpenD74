// Disassemble C6000 code at the image base and print the first N instructions.
// Arg0: outfile, Arg1: count (decimal)
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Instruction;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import java.io.*;

public class C6kDump extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        int count = a.length > 1 ? Integer.parseInt(a[1]) : 64;
        Address base = currentProgram.getMinAddress();
        out.println("image base " + base + "  max " + currentProgram.getMaxAddress());
        // disassemble a run from base
        new DisassembleCommand(base, null, true).applyTo(currentProgram, monitor);
        Instruction ins = getInstructionAt(base);
        int n = 0;
        Address at = base;
        while (n < count) {
            ins = getInstructionAt(at);
            if (ins == null) {
                // try disassembling here
                new DisassembleCommand(at, null, false).applyTo(currentProgram, monitor);
                ins = getInstructionAt(at);
            }
            if (ins == null) {
                out.println(at + ":  (no instruction)");
                at = at.add(4);
            } else {
                out.println(at + ":  " + ins.toString());
                at = at.add(ins.getLength());
            }
            n++;
        }
        out.flush(); out.close();
        println("c6k dump written");
    }
}
