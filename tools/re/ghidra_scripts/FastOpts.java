// Disables slow analyzers for a fast headless import.
// "Demangler Microsoft" stays off: UE5 compiles UObject/AActor with /GR-, so only
// ~776 RTTI-bearing classes exist and demangling adds import time for little gain.
// "Windows x86 PE Exception Handling" stays off: it creates ~800k
// RUNTIME_FUNCTION/UNWIND_INFO database structs on an exe of this size. Function
// bounds are available without it through `uv run tools/s2_re.py pdata <rva>`.
import ghidra.app.script.GhidraScript;

public class FastOpts extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] off = {"Decompiler Parameter ID", "Decompiler Switch Analysis", "Stack", "Aggressive Instruction Finder",
                        "Non-Returning Functions - Discovered", "PDB Universal", "Demangler Microsoft", "Windows x86 PE Exception Handling"};
        for (String o : off) { try { setAnalysisOption(currentProgram, o, "false"); println("off: " + o); } catch (Exception e) { println("skipped: " + o); } }
    }
}
