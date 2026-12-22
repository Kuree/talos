// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-object-array-plans.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-object-array-plans.sv
// RUN: %t/bytecode +stop | FileCheck %S/random-object-array-plans.sv --check-prefix=STOP
