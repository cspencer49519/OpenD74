// Memory map + peripheral labels for TH-D74 firmware loaded raw at 0xC0000000.
// Arg 0: directory with the extracted section .bin files (re/v111).
//@category THD74
import ghidra.app.script.GhidraScript;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.SourceType;
import java.io.*;

public class THD74Map extends GhidraScript {

    void fileBlock(String name, long addr, File f) throws Exception {
        if (!f.exists()) { println("MISSING " + f); return; }
        Memory mem = currentProgram.getMemory();
        try (InputStream in = new FileInputStream(f)) {
            MemoryBlock b = mem.createInitializedBlock(name, toAddr(addr), in, f.length(), monitor, false);
            b.setRead(true); b.setWrite(false); b.setExecute(false);
        }
    }

    void ram(String name, long addr, long len, boolean exec, boolean io) throws Exception {
        MemoryBlock b = currentProgram.getMemory().createUninitializedBlock(name, toAddr(addr), len, false);
        b.setRead(true); b.setWrite(true); b.setExecute(exec); b.setVolatile(io);
    }

    void label(long addr, String name) {
        try { currentProgram.getSymbolTable().createLabel(toAddr(addr), name, SourceType.USER_DEFINED); }
        catch (Exception e) { }
    }

    public void run() throws Exception {
        File dir = new File(getScriptArgs()[0]);
        Memory mem = currentProgram.getMemory();

        MemoryBlock fw = mem.getBlock(toAddr(0xC0000000L));
        fw.setName("FW_DDR"); fw.setWrite(true); fw.setExecute(true);
        long fwEnd = 0xC0000000L + fw.getSize();
        ram("DDR_RAM", fwEnd, 0xC4000000L - fwEnd, false, false);

        fileBlock("FLASH_FIRMWARE", 0x60200000L, new File(dir, "00_FIRMWARE_00200000.bin"));
        fileBlock("FLASH_IMAGE_DATA", 0x60600000L, new File(dir, "01_IMAGE_DATA_00600000.bin"));
        fileBlock("FLASH_DATA_00E0", 0x60E00000L, new File(dir, "02_DATA_00E0_00e00000.bin"));
        fileBlock("FLASH_DATA_0100", 0x61000000L, new File(dir, "03_DATA_0100_01000000.bin"));
        fileBlock("FLASH_FONT", 0x61500000L, new File(dir, "04_FONT_DATA_01500000.bin"));
        ram("FLASH_BOOT", 0x60000000L, 0x200000L, false, false);

        ram("SHARED_RAM", 0x80000000L, 0x20000L, true, false);
        ram("ARM_LOCAL_RAM", 0xFFFF0000L, 0x2000L, true, false);
        ram("DSP_L2", 0x11800000L, 0x40000L, false, false);
        ram("IO_PERIPH0", 0x01C00000L, 0x200000L, false, true);
        ram("IO_PERIPH1", 0x01E00000L, 0x200000L, false, true);
        ram("IO_EMIFA_CFG", 0x68000000L, 0x8000L, false, true);
        ram("IO_DDR_CTRL", 0xB0000000L, 0x8000L, false, true);
        ram("IO_AINTC", 0xFFFEE000L, 0x2000L, false, true);

        long[][] io = {
            {0x01C00000L,0},{0x01C10000L,1},{0x01C11000L,2},{0x01C14000L,3},{0x01C20000L,4},
            {0x01C21000L,5},{0x01C22000L,6},{0x01C23000L,7},{0x01C40000L,8},{0x01C41000L,9},
            {0x01C42000L,10},{0x01D00000L,11},{0x01D0C000L,12},{0x01D0D000L,13},{0x01E00000L,14},
            {0x01E26000L,15},{0x01E27000L,16},{0x01E28000L,17},{0x01E2C000L,18},{0x01E1A000L,19},
            {0x01E1B000L,20},{0x01E13000L,21},{0x01E20000L,22},{0x68000000L,23},{0xB0000000L,24},
            {0xFFFEE000L,25},
        };
        String[] ion = {"EDMA3_CC0","PSC0","PLLC0","SYSCFG0","TIMER64P0","TIMER64P1","I2C0","RTC",
            "MMCSD0","SPI0","UART0","MCASP0","UART1","UART2","USB0_OTG","GPIO","PSC1","I2C1",
            "SYSCFG1","PLLC1","MMCSD1","LCDC","EMAC","EMIFA_CFG","DDR2_CTRL","AINTC"};
        for (long[] s : io) label(s[0], ion[(int)s[1]]);

        label(0xC0000000L, "vec_reset");
        label(0xC0000040L, "hdr_commit_trailer_ZZzo");
        label(0xC0000062L, "hdr_checkbytes");
        label(0xC0000080L, "hdr_name");
        label(0xC00000A0L, "hdr_version");
        label(0xC00000C0L, "hdr_copy_desc0");
        label(0xC00000E0L, "hdr_copy_desc1");
        println("THD74Map done; FW end " + Long.toHexString(fwEnd));
    }
}
