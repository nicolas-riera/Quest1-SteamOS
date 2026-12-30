// Q1Xref.java — headless: print references (callers / data refs) to a list of addresses.
// args[0] = comma-separated hex addresses (e.g. "0x10df8,0x10e58"); args[1] = output file.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import java.io.*;

public class Q1Xref extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String[] addrs = args[0].split(",");
        PrintWriter out = new PrintWriter(new FileWriter(args[1]));
        ReferenceManager rm = currentProgram.getReferenceManager();
        FunctionManager fm = currentProgram.getFunctionManager();
        for (String a : addrs) {
            String t = a.trim();
            Address target = currentProgram.getAddressFactory().getAddress(t);
            out.println("=== refs to " + t + " ===");
            ReferenceIterator it = rm.getReferencesTo(target);
            int n = 0;
            while (it.hasNext()) {
                Reference r = it.next();
                Address from = r.getFromAddress();
                Function f = fm.getFunctionContaining(from);
                String fn = (f == null) ? "?" : (f.getName() + "@" + f.getEntryPoint());
                out.println("  " + from + "  " + r.getReferenceType() + "  in " + fn);
                n++;
            }
            if (n == 0) out.println("  (none)");
        }
        out.close();
    }
}
