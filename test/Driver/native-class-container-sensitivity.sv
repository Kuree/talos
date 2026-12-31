// RUN: talos -O3 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: FileCheck %s < %t.native.out
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | diff -u %t.native.out -

class container_holder;
  int values[$];
endclass

module native_class_container_sensitivity;
  container_holder holder;
  int sink;

  always_comb begin
    sink = holder == null ? -2
                          : (holder.values.size() ? holder.values[0] : -1);
    $display("class-wake %0d", sink);
  end

  initial begin
    #1 holder = new;
    holder.values = '{1};
    #1 holder.values[0] = 7;
    #1 holder.values.reverse();
    #1 holder.values.delete();
    #1 holder = new;
    holder.values = '{9};
    #1 $finish;
  end

  // The null test keeps the handle in the inferred list (9.2.2.2.1).
  // CHECK: class-wake -2
  // CHECK-NEXT: class-wake 1
  // CHECK-NEXT: class-wake 9
endmodule
