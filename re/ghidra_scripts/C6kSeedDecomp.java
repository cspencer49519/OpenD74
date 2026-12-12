// Seed functions from a list of entry addresses, analyze, then decompile the
// functions containing given addresses.
// Args: entries_file  out_file  addr1 [addr2 ...]
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;

public class C6kSeedDecomp extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        List<String> lines = Files.readAllLines(Paths.get(a[0]));
        int made = 0;
        for (String l : lines) {
            l = l.trim();
            if (l.isEmpty()) continue;
            Address ad = toAddr(Long.parseLong(l, 16));
            if (getFunctionAt(ad) != null) continue;
            new DisassembleCommand(ad, null, true).applyTo(currentProgram, monitor);
            if (new CreateFunctionCmd(ad).applyTo(currentProgram, monitor)) made++;
        }
        println("seeded functions: " + made);
        analyzeChanges(currentProgram);

        PrintWriter out = new PrintWriter(new FileWriter(a[1]));
        out.println("functions now: " + currentProgram.getFunctionManager().getFunctionCount());
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Set<Function> done = new HashSet<>();
        for (int i = 2; i < a.length; i++) {
            Address ad = toAddr(Long.parseLong(a[i], 16));
            Function f = getFunctionContaining(ad);
            out.println("\n########## " + a[i] + " -> " + (f == null ? "NO FUNCTION" : f.getName() + " @ " + f.getEntryPoint()));
            if (f == null || !done.add(f)) continue;
            DecompileResults r = di.decompileFunction(f, 90, monitor);
            out.println(r != null && r.decompileCompleted() ? r.getDecompiledFunction().getC() : "  <decompile failed>");
        }
        out.close();
        println("decomp written");
    }
}
