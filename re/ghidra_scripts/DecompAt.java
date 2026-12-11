// Decompiles the function containing each address and lists its callers.
// args: <outdir> <addr>[,<addr>...]   addresses accept 0x-prefixed hex and RVAs, which
// are rebased on the program image base.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class DecompAt extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        File out = new File(a[0]); out.mkdirs();
        long base = currentProgram.getImageBase().getOffset();
        DecompInterface di = new DecompInterface();
        try {
            di.openProgram(currentProgram);
            try (PrintWriter idx = new PrintWriter(new OutputStreamWriter(
                    new FileOutputStream(new File(out, "decomp_index.txt")), StandardCharsets.UTF_8))) {
                for (String s : String.join(",", Arrays.copyOfRange(a, 1, a.length)).split(",")) {
                    String text = s.trim();
                    if (text.isEmpty()) continue;
                    long addr = Long.parseLong(text.replaceFirst("^0x", ""), 16);
                    if (addr < base) addr += base;  // RVA input
                    Address ad = toAddr(addr);
                    Function f = getFunctionContaining(ad);
                    if (f == null) { idx.println(text + ": no function"); continue; }
                    idx.println(text + " -> " + f.getName() + " @ " + f.getEntryPoint());
                    Set<String> callers = new TreeSet<>();
                    for (Reference r : getReferencesTo(f.getEntryPoint())) {
                        Function c = getFunctionContaining(r.getFromAddress());
                        callers.add((c == null ? "?" : c.getEntryPoint().toString()) + " (" + r.getFromAddress() + ")");
                    }
                    for (String c : callers) idx.println("    caller " + c);
                    DecompileResults r = di.decompileFunction(f, 90, monitor);
                    if (r.decompileCompleted() && r.getDecompiledFunction() != null) {
                        File body = new File(out, "f_" + f.getEntryPoint() + ".c");
                        try (PrintWriter w = new PrintWriter(new OutputStreamWriter(
                                new FileOutputStream(body), StandardCharsets.UTF_8))) {
                            w.println(r.getDecompiledFunction().getC());
                        }
                    }
                }
            }
        } finally {
            di.dispose();
        }
    }
}
