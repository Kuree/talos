// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always @* waits on the elements of an object's queue also when its statement
// passes a queue to a function, which works on a copy; a function that changes
// the queue itself is seen at the next wait (IEEE 1800-2023 9.4.2.2, 13.5.1).

typedef int numbers[$];

class holder;
  numbers items[$];
endclass

module top;
  holder object;
  numbers plain, list[$];
  int result, runs, moved, step;

  function automatic int extend(numbers copy, int value);
    copy.push_back(value);
    return copy.size();
  endfunction
  function automatic void shift;
    numbers front = '{1, 2, 3};
    if (list.size() < 3) list.push_front(front);
  endfunction

  always @* begin
    result = extend(plain, 1);
    if (object != null) result = result * 10 + object.items[0].size();
    runs++;
  end
  always @* begin
    moved = extend(plain, step) * 10 + list[0].size();
    shift;
  end

  initial begin
    holder other = new;
    automatic numbers one = '{1};
    other.items.push_back(one);
    list.push_back(one);
    #1 object = other;
    // CHECK: 11 1
    #1 $display("%0d %0d", result, runs);
    object.items[0].push_back(5);
    // CHECK: 12 2
    #1 $display("%0d %0d", result, runs);
    plain.push_back(7);
    // CHECK: 22 3 23
    #1 $display("%0d %0d %0d", result, runs, moved);
    list[0].push_back(8);
    // CHECK: 24
    #1 $display("%0d", moved);
    $finish(0);
  end
endmodule
