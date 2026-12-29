// Q1Dump: headless post-analysis dump for the Quest 1 SyncBoss nRF52832 firmware.
// Writes a report (functions, and code that references target strings via the firmware's
// token-logging descriptor structs, found with a 2-hop little-endian pointer search) so the
// Touch Plus DM send/recv + pair-command handler can be located. Output path is argv[0].
//
// Run (headless):
//   analyzeHeadless <projDir> q1 -import q1-syncboss.bin -processor ARM:LE:32:Cortex \
//       -loader BinaryLoader -loader-baseAddr 0x0 -scriptPath <dir> -postScript Q1Dump.java <outfile>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class Q1Dump extends GhidraScript {

    PrintWriter out;

    // keywords whose strings point us at the DM / pairing / whitelist / crypto code
    static final String[] KW = {
        "pulsar_dm_host", "pulsar_dm", "dm_host", "dmm", "DM session", "DM device",
        "pair", "whitelist", "ecdh", "x25519", "secure", "pulsar_crypto", "nonce",
        "pulsar_cl_host", "pulsar_queue", "dispatch_cmd", "AES key", "pdk", "global key",
        "public key", "pairing", "santanamgr", "beacon"
    };

    long le32(Address a) throws Exception {
        byte[] b = new byte[4];
        currentProgram.getMemory().getBytes(a, b);
        return (b[0] & 0xffL) | ((b[1] & 0xffL) << 8) | ((b[2] & 0xffL) << 16) | ((b[3] & 0xffL) << 24);
    }

    // find every address in memory holding the little-endian 32-bit value `val`
    List<Address> findPtrs(long val) throws Exception {
        List<Address> hits = new ArrayList<>();
        byte[] pat = new byte[]{(byte) val, (byte) (val >> 8), (byte) (val >> 16), (byte) (val >> 24)};
        Address a = currentProgram.getMinAddress();
        Address max = currentProgram.getMaxAddress();
        while (a != null && a.compareTo(max) < 0) {
            Address f = currentProgram.getMemory().findBytes(a, max, pat, null, true, monitor);
            if (f == null) break;
            hits.add(f);
            a = f.add(2); // step 2 (thumb/word granularity), bounded
            if (hits.size() > 64) break;
        }
        return hits;
    }

    String funcAt(Address a) {
        Function f = getFunctionContaining(a);
        return f == null ? "(no func)" : (f.getName() + " @" + f.getEntryPoint());
    }

    public void run() throws Exception {
        String outpath = null;
        String[] args = getScriptArgs();
        if (args.length > 0) outpath = args[0];
        else outpath = "/tmp/q1dump.txt";
        out = new PrintWriter(new FileWriter(outpath));

        FunctionManager fm = currentProgram.getFunctionManager();
        out.println("# base=" + currentProgram.getImageBase() + " min=" + currentProgram.getMinAddress()
                + " max=" + currentProgram.getMaxAddress());
        int nf = 0;
        for (Function f : fm.getFunctions(true)) nf++;
        out.println("# functions: " + nf);

        // 1) all functions
        out.println("\n==== FUNCTIONS ====");
        for (Function f : fm.getFunctions(true))
            out.println(f.getEntryPoint() + "\t" + f.getBody().getNumAddresses() + "\t" + f.getName());

        // 2) strings matching KW, with 2-hop pointer search to code
        out.println("\n==== KEYWORD STRINGS -> DESCRIPTOR -> CODE ====");
        DataIterator di = currentProgram.getListing().getDefinedData(true);
        int scount = 0;
        while (di.hasNext() && !monitor.isCancelled()) {
            Data d = di.next();
            if (d == null || !d.hasStringValue()) continue;
            String s = d.getDefaultValueRepresentation();
            String low = s.toLowerCase();
            boolean match = false;
            for (String k : KW) if (low.contains(k.toLowerCase())) { match = true; break; }
            if (!match) continue;
            scount++;
            Address sa = d.getAddress();
            out.println("\nSTR " + sa + "  " + s.replaceAll("\\s+", " "));
            // direct refs
            ReferenceIterator ri = currentProgram.getReferenceManager().getReferencesTo(sa);
            while (ri.hasNext()) {
                Reference r = ri.next();
                out.println("   direct-ref " + r.getFromAddress() + " in " + funcAt(r.getFromAddress()));
            }
            // hop1: pointers to the string (descriptor structs)
            for (Address p1 : findPtrs(sa.getOffset())) {
                out.println("   ptr1 @" + p1 + " (" + funcAt(p1) + ")");
                // hop2: pointers to the descriptor
                for (Address p2 : findPtrs(p1.getOffset())) {
                    out.println("      ptr2 @" + p2 + " -> code " + funcAt(p2));
                }
            }
        }
        out.println("\n# matched strings: " + scount);
        out.close();
        println("Q1Dump wrote " + outpath);
    }
}
