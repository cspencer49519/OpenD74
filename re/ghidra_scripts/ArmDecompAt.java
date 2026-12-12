// Decompile Thumb functions at given entry addresses (creating them if needed).
// Args: outfile addr1 [addr2 ...]   (hex, no 0x)
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.lang.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.math.BigInteger;

public class ArmDecompAt extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        Register tmode = currentProgram.getRegister("TMode");
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (int i = 1; i < a.length; i++) {
            Address ad = toAddr(Long.parseLong(a[i], 16));
            Function f = getFunctionAt(ad);
            if (f == null) {
                if (tmode != null) {
                    try {
                        currentProgram.getProgramContext().setValue(tmode, ad, ad.add(1), BigInteger.ONE);
                    } catch (Exception e) { }
                }
                new DisassembleCommand(ad, null, true).applyTo(currentProgram, monitor);
                new CreateFunctionCmd(ad).applyTo(currentProgram, monitor);
                f = getFunctionAt(ad);
            }
            out.println("\n########## " + a[i] + " -> " + (f == null ? "NO FUNCTION" : f.getName()));
            if (f == null) continue;
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            out.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : ("decompile failed: " + r.getErrorMessage()));
        }
        out.close();
    }
}
