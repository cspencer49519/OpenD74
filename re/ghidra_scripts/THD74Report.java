// Post-analysis report for TH-D74 firmware. Writes findings to re/report.txt.
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class THD74Report extends GhidraScript {

    PrintWriter out;
    Memory mem;

    List<Address> refsToConst(long val) throws Exception {
        // find pointers in the image whose stored value == val (likely literal pools)
        List<Address> hits = new ArrayList<>();
        Address a = toAddr(0xC0000000L), end = toAddr(0xC027FFFCL);
        while (a.compareTo(end) < 0) {
            try { if ((mem.getInt(a) & 0xFFFFFFFFL) == val) hits.add(a); } catch (Exception e) {}
            a = a.add(4);
            if (hits.size() > 40) break;
        }
        return hits;
    }

    void section(String t) { out.println("\n===== " + t + " ====="); }

    public void run() throws Exception {
        mem = currentProgram.getMemory();
        out = new PrintWriter(new FileWriter(new File(getScriptArgs()[0])));

        FunctionManager fm = currentProgram.getFunctionManager();
        out.println("functions found: " + fm.getFunctionCount());

        section("literal-pool pointers to the checkbyte address (flash & ddr)");
        for (long v : new long[]{0x60200062L, 0x00200062L, 0xC0000062L, 0x60200040L, 0xC0000040L}) {
            List<Address> h = refsToConst(v);
            out.println(String.format("0x%08x :", v));
            for (Address a : h) {
                out.print("  @" + a);
                Reference[] rs = getReferencesTo(a);
                for (Reference r : rs) out.print("  <- " + r.getFromAddress());
                Function f = fm.getFunctionContaining(a);
                out.println(f != null ? ("  in " + f.getName()) : "");
            }
        }

        section("literal-pool pointers to checkbyte VALUES 0x15bc / 0xbc15");
        for (long v : new long[]{0x15bcL, 0xbc15L, 0x000015bcL}) {
            for (Address a : refsToConst(v)) out.println(String.format("0x%04x @ %s", v, a));
        }

        section("copy descriptors at header (confirm load address)");
        for (long a = 0xC00000C0L; a <= 0xC00000F0L; a += 4)
            out.println(String.format("  [%08x] = %08x", a, mem.getInt(toAddr(a)) & 0xFFFFFFFFL));

        out.flush();
        out.close();
        println("report written");
    }
}
