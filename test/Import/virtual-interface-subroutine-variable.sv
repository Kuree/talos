// RUN: %talos --std=1800-2023 -emit-talos %s -o - | FileCheck %s

// A variable of a subroutine or of a named block of the interface is named by
// its place in the interface, so that it is not taken for the member b of the
// interface itself. An escaped name keeps its spelling, since its period is no
// separator (IEEE 1800-2023 5.6.1, 23.6, 25.9).
interface bus;
  int b;
  int \f.b ;
  function static void f(input int b); endfunction
  initial begin : blk
    static int b;
  end
endinterface

module top;
  bus z();
  virtual bus v = z;
  int x;
  initial begin
    // CHECK: member_access <{{.*}}member_name = "f.b"
    x = v.f.b;
    // CHECK: member_access <{{.*}}member_name = "blk.b"
    x = v.blk.b;
    // CHECK: member_access <{{.*}}member_name = "b"
    x = v.b;
    // CHECK: member_access <{{.*}}member_name = "\\f.b "
    x = v.\f.b ;
  end
endmodule
