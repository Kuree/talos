// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/inout-argument-evaluated-once.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// An inout argument is copied in on the call and copied out on return (IEEE
// 1800-2023 13.5.1). A call, an increment or an assignment that its index or
// its object contains is evaluated once, so both copies name one variable. An
// index that the subroutine changes is read again on return (4.9.7).

class item;
  int value;
  int list[$];
  function new(inout int o);
    o += 10;
  endfunction
  function void bump(inout int o);
    o++;
  endfunction
  task later(inout int o);
    #1 o++;
  endtask
endclass

module top;
  import "DPI-C" function void native_bump(inout int o);
  import "DPI-C" function void native_open(inout int o[]);
  int a[4], table_[int], rows[2][2], k, calls;
  logic [7:0] bytes_[] = new[4];
  item items[2], made;
  bit first;

  function automatic int bump(inout int o);
    o++;
    return 1;
  endfunction
  function automatic void bits_(inout logic [3:0] o);
    o++;
  endfunction
  task automatic later(inout int o);
    #1 o++;
  endtask
  task automatic move(inout int o);
    k = 3;
    o++;
  endtask
  function automatic int next();
    calls++;
    return calls;
  endfunction
  function automatic item pick();
    calls++;
    return items[calls % 2];
  endfunction
  task clear();
    k = 0;
    calls = 0;
    a = '{0, 0, 0, 0};
  endtask

  initial begin
    items[0] = new(k);
    items[1] = new(k);
    // CHECK: function '{1, 0, 0, 0} 1
    clear(); void'(bump(a[k++])); $display("function %p %0d", a, k);
    // CHECK-NEXT: task '{0, 1, 0, 0} 1
    clear(); later(a[++k]); $display("task %p %0d", a, k);
    // CHECK-NEXT: method '{1, 0, 0, 0} 1
    clear(); items[0].bump(a[k++]); $display("method %p %0d", a, k);
    // CHECK-NEXT: method '{1, 0, 0, 0} 1
    clear(); items[0].later(a[k++]); $display("method %p %0d", a, k);
    // CHECK-NEXT: new '{10, 0, 0, 0} 1
    clear(); made = new(a[k++]); $display("new %p %0d", a, k);
    // CHECK-NEXT: assigned '{0, 0, 1, 0}
    clear(); void'(bump(a[(k = 2)])); $display("assigned %p", a);
    // CHECK-NEXT: either '{1, 0, 0, 0} 1
    clear(); first = 1; void'(bump(a[first ? k++ : --k]));
    $display("either %p %0d", a, k);
    // CHECK-NEXT: either '{2, 0, 0, 0} 0
    first = 0; void'(bump(a[first ? k++ : --k]));
    $display("either %p %0d", a, k);
    // CHECK-NEXT: nested '{1, 1, 0, 0} 1
    clear(); void'(bump(a[bump(a[k++])])); $display("nested %p %0d", a, k);
    // CHECK-NEXT: key '{1:1} 1
    clear(); void'(bump(table_[next()])); $display("key %p %0d", table_, calls);
    // CHECK-NEXT: object 0 1 1
    clear(); void'(bump(pick().value));
    $display("object %0d %0d %0d", items[0].value, items[1].value, calls);
    // CHECK-NEXT: last '{5, 7} 1
    clear(); items[1].list = '{5, 6}; void'(bump(pick().list[$]));
    $display("last %p %0d", items[1].list, calls);
    // CHECK-NEXT: bits 00 01 00 1
    clear(); bytes_ = '{0, 0, 0, 0}; bits_(bytes_[next()][3:0]);
    $display("bits %h %h %h %0d", bytes_[0], bytes_[1], bytes_[2], calls);
    // CHECK-NEXT: native '{1, 0, 0, 0} 1
    clear(); native_bump(a[k++]); $display("native %p %0d", a, k);
    // CHECK-NEXT: open '{'{1, 1}, '{0, 0}} 1
    clear(); native_open(rows[k++]); $display("open %p %0d", rows, k);
    // CHECK-NEXT: moved '{0, 0, 0, 1}
    clear(); move(a[k]); $display("moved %p", a);
    $finish(0);
  end
endmodule
