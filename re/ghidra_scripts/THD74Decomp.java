// Decompile functions that reference given literal-pool addresses. Args: outfile addr[,addr...]
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.app.decompiler.*;
import java.io.*;
import java.util.*;

public class THD74Decomp extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        FunctionManager fm = currentProgram.getFunctionManager();

        Set<Function> done = new HashSet<>();
        for (int i = 1; i < a.length; i++) {
            Address lit = toAddr(Long.parseLong(a[i], 16));
            out.println("\n########## literal pool @ " + lit + " value=" +
                String.format("%08x", currentProgram.getMemory().getInt(lit) & 0xFFFFFFFFL));
            // references to this literal location
            ReferenceIterator ri = currentProgram.getReferenceManager().getReferencesTo(lit);
            Set<Function> funcs = new LinkedHashSet<>();
            for (Reference r : ri) {
                Function f = fm.getFunctionContaining(r.getFromAddress());
                out.println("  ref from " + r.getFromAddress() + (f != null ? " in " + f.getName() : " (no func)"));
                if (f != null) funcs.add(f);
            }
            for (Function f : funcs) {
                if (!done.add(f)) continue;
                out.println("\n---- " + f.getName() + " @ " + f.getEntryPoint() + " ----");
                DecompileResults dr = di.decompileFunction(f, 60, monitor);
                if (dr != null && dr.decompileCompleted())
                    out.println(dr.getDecompiledFunction().getC());
                else out.println("  <decompile failed>");
            }
        }
        out.flush(); out.close();
        println("decomp written");
    }
}
