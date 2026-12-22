// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-drive-same-statement-order.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-drive-same-statement-order.sv
