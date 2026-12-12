// List all references (Ghidra-resolved, incl. constant-propagated) into OMAP-L138
// peripheral ranges, grouped by peripheral and referencing function.
// Arg0: out file
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class PeriphRefs extends GhidraScript {
    String[][] P = {
        {"01C00000","01C07FFF","EDMA3_CC0"},{"01C10000","01C10FFF","PSC0"},
        {"01C14000","01C14FFF","SYSCFG0"},{"01C20000","01C21FFF","TIMER0/1"},
        {"01C22000","01C22FFF","I2C0"},{"01C40000","01C40FFF","MMCSD0"},
        {"01C41000","01C41FFF","SPI0"},{"01C42000","01C42FFF","UART0"},
        {"01D00000","01D02FFF","McASP0"},{"01D0C000","01D0CFFF","UART1"},
        {"01D0D000","01D0DFFF","UART2"},{"01D10000","01D10FFF","McBSP0"},
        {"01D11000","01D11FFF","McBSP1"},{"01E00000","01E0FFFF","USB0"},
        {"01E13000","01E13FFF","LCDC"},{"01E16000","01E16FFF","uPP"},
        {"01E1B000","01E1BFFF","MMCSD1"},{"01E26000","01E26FFF","GPIO"},
        {"01E27000","01E27FFF","PSC1"},{"01E28000","01E28FFF","I2C1"},
        {"01E30000","01E37FFF","EDMA3_CC1"},{"01F0C000","01F0DFFF","TIMER2/3"},
        {"01F0E000","01F0EFFF","SPI1"},{"68000000","68007FFF","EMIFA_CFG"},
        {"62000000","63FFFFFF","EMIFA_CS3"},{"64000000","65FFFFFF","EMIFA_CS4"},
        {"66000000","67FFFFFF","EMIFA_CS5"},
    };
    public void run() throws Exception {
        PrintWriter out = new PrintWriter(new FileWriter(getScriptArgs()[0]));
        ReferenceManager rm = currentProgram.getReferenceManager();
        FunctionManager fm = currentProgram.getFunctionManager();
        for (String[] p : P) {
            Address lo = toAddr(Long.parseLong(p[0],16)), hi = toAddr(Long.parseLong(p[1],16));
            AddressSet set = new AddressSet(lo, hi);
            Map<String,Set<String>> byFunc = new TreeMap<>();
            int total = 0;
            AddressIterator it = rm.getReferenceDestinationIterator(set, true);
            while (it.hasNext()) {
                Address dst = it.next();
                for (Reference r : rm.getReferencesTo(dst)) {
                    Function f = fm.getFunctionContaining(r.getFromAddress());
                    String fn = f == null ? ("<nofunc " + r.getFromAddress() + ">") : (f.getName() + "@" + f.getEntryPoint());
                    byFunc.computeIfAbsent(fn, k -> new TreeSet<>()).add(dst.toString());
                    total++;
                }
            }
            if (total == 0) continue;
            out.println("=== " + p[2] + " : " + total + " refs, " + byFunc.size() + " functions");
            int n = 0;
            for (Map.Entry<String,Set<String>> e : byFunc.entrySet()) {
                if (n++ >= 12) { out.println("   ..."); break; }
                out.println("   " + e.getKey() + "  -> " + e.getValue());
            }
        }
        out.close();
        println("periph refs written");
    }
}
