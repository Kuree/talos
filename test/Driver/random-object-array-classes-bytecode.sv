// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-object-array-classes.sv -o %t/bytecode
// RUN: not --status=19 %t/bytecode 2> %t/errors | FileCheck %S/random-object-array-classes.sv
// RUN: FileCheck %S/random-object-array-classes.sv --check-prefix=ERROR < %t/errors
