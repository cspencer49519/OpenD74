// Dump word context + xrefs around given addresses. Args: outfile addr[,addr...]
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.mem.*;
import java.io.*;

public class THD74Ctx extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        Memory mem = currentProgram.getMemory();
        for (int i = 1; i < a.length; i++) {
            long c = Long.parseLong(a[i], 16);
            out.println("\n##### context around " + Long.toHexString(c));
            for (long p = c - 0x30; p <= c + 0x30; p += 4) {
                Address ad = toAddr(p);
                long v;
                try { v = mem.getInt(ad) & 0xFFFFFFFFL; } catch (Exception e) { out.println(Long.toHexString(p)+" ?"); continue; }
                StringBuilder sb = new StringBuilder(String.format("%08x: %08x", p, v));
                if (p == c) sb.append("   <== target");
                ReferenceIterator ri = currentProgram.getReferenceManager().getReferencesTo(ad);
                for (Reference r : ri) sb.append("   <- " + r.getFromAddress() + "(" + r.getReferenceType() + ")");
                out.println(sb);
            }
        }
        out.flush(); out.close();
        println("ctx written");
    }
}
