// Decompile all callers of the given function entry addresses (one level).
// Args: out_file  maxCallersPerTarget  entry1 [entry2 ...]
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class CallersDecomp extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        int max = Integer.parseInt(a[1]);
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        FunctionManager fm = currentProgram.getFunctionManager();
        for (int i = 2; i < a.length; i++) {
            Address ep = toAddr(Long.parseLong(a[i], 16));
            Set<Function> callers = new LinkedHashSet<>();
            for (Reference r : getReferencesTo(ep)) {
                Function f = fm.getFunctionContaining(r.getFromAddress());
                if (f != null) callers.add(f);
            }
            out.println("\n################ callers of " + a[i] + ": " + callers.size());
            int n = 0;
            for (Function f : callers) {
                if (n++ >= max) { out.println("... (more)"); break; }
                out.println("\n---- " + f.getName() + " @ " + f.getEntryPoint() + " ----");
                DecompileResults r = di.decompileFunction(f, 60, monitor);
                out.println(r != null && r.decompileCompleted() ? r.getDecompiledFunction().getC() : "<decompile failed>");
            }
        }
        out.close();
        println("callers written");
    }
}
