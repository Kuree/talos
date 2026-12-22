// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/randomize-pre-randomize-new-class.sv -o %t/bytecode
// RUN: not --status=19 %t/bytecode 2>&1 | FileCheck %S/randomize-pre-randomize-new-class.sv
