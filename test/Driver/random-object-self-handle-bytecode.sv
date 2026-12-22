// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-object-self-handle.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-object-self-handle.sv
// RUN: not %t/bytecode +beyond 2>&1 | FileCheck %S/random-object-self-handle.sv --check-prefix=BEYOND
