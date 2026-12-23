// RUN: talos -O1 --execution-tier=bytecode %S/covergroup-bin-bounds.sv -o %t
// RUN: %t | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=OK
// RUN: not %t +case=1 2>&1 | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=REPEAT
// RUN: not %t +case=2 2>&1 | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=REPEATS
// RUN: not %t +case=3 2>&1 | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=SIZE
// RUN: not %t +case=4 2>&1 | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=VALUES
// RUN: not %t +case=5 2>&1 | FileCheck %S/covergroup-bin-bounds.sv --check-prefix=BINS
