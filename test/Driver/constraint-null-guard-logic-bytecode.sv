// RUN: talos -O0 --execution-tier=bytecode %S/constraint-null-guard-logic.sv -o %t
// RUN: not --status=19 %t 2> %t.err | FileCheck %S/constraint-null-guard-logic.sv
// RUN: FileCheck %S/constraint-null-guard-logic.sv --check-prefix=SYMBOLS --implicit-check-not='error:' < %t.err
