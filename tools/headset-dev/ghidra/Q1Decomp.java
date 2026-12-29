// Q1Decomp: decompile the functions containing a list of addresses (argv[0] = comma-separated hex),
// writing C to argv[1]. Used to read the Quest 1 SyncBoss DM/pairing/crypto code.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import java.io.*;
import java.util.*;

public class Q1Decomp extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String addrs = args.length > 0 ? args[0] : "";
        String outpath = args.length > 1 ? args[1] : "/tmp/q1decomp.txt";
        PrintWriter out = new PrintWriter(new FileWriter(outpath));

        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);

        LinkedHashSet<Function> funcs = new LinkedHashSet<>();
        for (String h : addrs.split(",")) {
            h = h.trim();
            if (h.isEmpty()) continue;
            long v = Long.parseLong(h.replace("0x", ""), 16);
            Address a = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(v);
            Function f = getFunctionContaining(a);
            if (f == null) { out.println("// no function containing " + a); continue; }
            funcs.add(f);
        }
        for (Function f : funcs) {
            out.println("\n/* ===== " + f.getName() + " @" + f.getEntryPoint()
                    + "  size=" + f.getBody().getNumAddresses() + " ===== */");
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            if (r != null && r.decompileCompleted()) {
                out.println(r.getDecompiledFunction().getC());
                // list the functions this one calls (for following the call chain)
                Set<Function> called = f.getCalledFunctions(monitor);
                StringBuilder cb = new StringBuilder("// calls: ");
                for (Function c : called) cb.append(c.getName()).append("@").append(c.getEntryPoint()).append(" ");
                out.println(cb.toString());
            } else {
                out.println("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()));
            }
        }
        out.close();
        println("Q1Decomp wrote " + outpath);
    }
}
