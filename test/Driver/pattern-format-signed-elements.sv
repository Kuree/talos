// RUN: talos -O3 --execution-tier=native %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 21.2.1.6: %p prints each element of an array as it prints a
// single value of the element type, so a signed one keeps its sign in a
// dynamic array, a queue and an associative array as in a fixed one.
class holder;
  int data[] = '{-1, 2};
endclass

module top;
  typedef struct {
    int items[];
    int one;
  } record;
  typedef int pair[2];
  int fixed[2] = '{-1, -2};
  int dynamic[] = '{-1, -2};
  byte narrow[$] = '{-3};
  longint wide[] = '{-4};
  logic signed [6:0] four[$] = '{-5, 'x};
  bit signed [99:0] big[$] = '{-6};
  int unsigned plain[] = '{32'hffffffff};
  byte unsigned small_plain[$] = '{8'hff};
  int by_index[int];
  bit [7:0] by_signed[int];
  int by_name[string];
  int nested[][$];
  int fixed_in_queue[$][2] = '{'{-7, 8}};
  int unsigned by_pair[pair];
  record r;
  holder h = new;
  string text;

  function automatic void show(int values[]);
    $display("function %p", values);
  endfunction

  initial begin
    by_index[-2] = -3;
    by_signed[-2] = 8'hff;
    by_name["k"] = -4;
    nested = new[2];
    nested[0] = '{-1};
    nested[1] = '{-2, 3};
    by_pair['{-1, 1}] = 32'hffffffff;
    r.items = '{-1};
    r.one = -2;
    $display("%p %p %p %p", fixed, dynamic, narrow, wide);
    $display("%p %p", four, big);
    $display("%p %p", plain, small_plain);
    $display("%p %p %p", by_index, by_signed, by_name);
    $display("%p %p", nested, fixed_in_queue);
    $display("%p", by_pair);
    $display("%p %p", r, h.data);
    text = $sformatf("%p", dynamic);
    $display("%s", text);
    show(dynamic);
  end
endmodule

// CHECK: '{-1, -2} '{-1, -2} '{-3} '{-4}
// CHECK-NEXT: '{-5, x} '{-6}
// CHECK-NEXT: '{4294967295} '{255}
// CHECK-NEXT: '{-2:-3} '{-2:255} '{"k":-4}
// CHECK-NEXT: '{'{-1}, '{-2, 3}} '{'{-7, 8}}
// CHECK-NEXT: '{'{-1, 1}:4294967295}
// CHECK-NEXT: '{items:'{-1}, one:-2} '{-1, 2}
// CHECK-NEXT: '{-1, -2}
// CHECK-NEXT: function '{-1, -2}
