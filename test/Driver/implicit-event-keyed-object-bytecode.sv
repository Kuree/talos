// RUN: talos -O1 --execution-tier=bytecode %S/implicit-event-keyed-object.sv -o %t.exe
// RUN: %t.exe 2>%t.err | FileCheck %S/implicit-event-keyed-object.sv
// RUN: FileCheck --check-prefix=WARN --input-file=%t.err %S/implicit-event-keyed-object.sv
