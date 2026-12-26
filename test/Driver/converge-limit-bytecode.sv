// RUN: %talos --execution-tier=bytecode --vpi=off %S/converge-limit.sv -o %t.exe
// RUN: not %t.exe --converge-limit=100 +loop=comb 2>&1 | FileCheck %s --check-prefix=COMB
// RUN: not %t.exe --converge-limit=100 +loop=nba 2>&1 | FileCheck %s --check-prefix=NBA
// RUN: %t.exe --converge-limit=100 | FileCheck %s --check-prefix=ENDS --implicit-check-not=error

// IEEE 1800-2023 4.5: bytecode counts the runs of its processes too.

// COMB: error: the design did not converge at time 35: a process ran 100 times without time advancing
// COMB-DAG: still running: always_comb at {{.*}}converge-limit.sv:30:3 (top)
// COMB-DAG: still running: always_comb at {{.*}}converge-limit.sv:31:3 (top)
// COMB: --converge-limit=N raises it, 0 turns it off.
// NBA: error: the design did not converge at time 35: a process ran 100 times without time advancing
// NBA-NEXT: still running: always at {{.*}}converge-limit.sv:32:3 (top)
// NBA: --converge-limit=N raises it, 0 turns it off.
// ENDS: q=9
