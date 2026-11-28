// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_kill_caller_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7, 35.5.3: an exported function that a context import
// reenters may kill the process that called the import, also from inside a
// function, or another process. The killed caller ends; the other caller goes
// on. The export's kill reaches the caller through the import's status
// (dpi-export-kill-caller-bytecode.test runs this in bytecode).

// CHECK-NOT: after own kill
// CHECK: other: 4
// CHECK: status 4 0 4
// CHECK-NEXT: PASS
module top;
  process own, other, victim;
  import "DPI-C" context function void c_kill_self();
  import "DPI-C" context function void c_kill_other();
  function void sv_kill_self();
    process::self().kill();
  endfunction
  function void sv_kill_other();
    victim.kill();
  endfunction
  export "DPI-C" function sv_kill_self;
  export "DPI-C" function sv_kill_other;
  function automatic void through_function();
    c_kill_self();
    $display("after own kill in a function");
  endfunction
  initial begin
    own = process::self();
    #1 through_function();
    $display("after own kill");
  end
  initial begin
    victim = process::self();
    #10 $display("after own kill by another");
  end
  initial begin
    other = process::self();
    #2 c_kill_other();
    $display("other: %0d", victim.status());
  end
  initial begin
    #3 $display("status %0d %0d %0d", own.status(), other.status(),
                victim.status());
    $display("PASS");
  end
endmodule
