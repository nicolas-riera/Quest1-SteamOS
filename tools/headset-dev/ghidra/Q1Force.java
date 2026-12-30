// Q1Force: force-disassemble + create a function at each given address (argv[0] = comma-separated hex),
// then decompile it. For code Ghidra left unanalyzed (reached only via function pointers).
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.cmd.disassemble.ArmDisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.util.*;

public class Q1Force extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String addrs = args.length > 0 ? args[0] : "";
        String outpath = args.length > 1 ? args[1] : "/tmp/q1force.txt";
        PrintWriter out = new PrintWriter(new FileWriter(outpath));

        for (String h : addrs.split(",")) {
            h = h.trim();
            if (h.isEmpty()) continue;
            long v = Long.parseLong(h.replace("0x", ""), 16);
            Address a = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(v);
            // Thumb addresses are even here; force thumb disassembly (ARM:LE:32:Cortex is thumb)
            AddressSet set = new AddressSet(a);
            try {
                // remove any functions already defined within the range (e.g. tails)
                FunctionIterator fit = currentProgram.getFunctionManager()
                        .getFunctions(new AddressSet(a, a.add(0x400)), true);
                ArrayList<Address> toRemove = new ArrayList<>();
                for (Function ff : fit) toRemove.add(ff.getEntryPoint());
                for (Address ra : toRemove) removeFunctionAt(ra);
                // clear any data that is in the way
                clearListing(a, a.add(0x400));
            } catch (Exception e) { out.println("// clear failed @" + a + ": " + e); }
            ArmDisassembleCommand dis = new ArmDisassembleCommand(a, null, true); // true = thumb
            boolean ok = dis.applyTo(currentProgram, monitor);
            out.println("// disasm @" + a + " ok=" + ok);
            CreateFunctionCmd cf = new CreateFunctionCmd(a);
            boolean okf = cf.applyTo(currentProgram, monitor);
            out.println("// createfunc @" + a + " ok=" + okf);
        }

        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (String h : addrs.split(",")) {
            h = h.trim();
            if (h.isEmpty()) continue;
            long v = Long.parseLong(h.replace("0x", ""), 16);
            Address a = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(v);
            Function f = getFunctionContaining(a);
            if (f == null) { out.println("\n// STILL no function containing " + a); continue; }
            out.println("\n/* ===== " + f.getName() + " @" + f.getEntryPoint()
                    + "  size=" + f.getBody().getNumAddresses() + " ===== */");
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            if (r != null && r.decompileCompleted()) {
                out.println(r.getDecompiledFunction().getC());
                Set<Function> called = f.getCalledFunctions(monitor);
                StringBuilder cb = new StringBuilder("// calls: ");
                for (Function c : called) cb.append(c.getName()).append("@").append(c.getEntryPoint()).append(" ");
                out.println(cb.toString());
            } else {
                out.println("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()));
            }
        }
        out.close();
        println("Q1Force wrote " + outpath);
    }
}
