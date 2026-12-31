// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-four-state-array-method.sv -o %t/bytecode
// RUN: not --status=19 %t/bytecode 2> %t.err | FileCheck %S/constraint-four-state-array-method.sv
// RUN: FileCheck %S/constraint-four-state-array-method.sv --check-prefix=SYMBOLS --implicit-check-not='error:' < %t.err
