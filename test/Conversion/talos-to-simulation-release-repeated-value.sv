// RUN: talos -emit-sim %s > %t
// RUN: FileCheck %s < %t
// RUN: FileCheck %s --check-prefix=REUSE < %t
// RUN: talos -emit-sim --vpi=full %s > %t.full
// RUN: FileCheck %s --check-prefix=VPI < %t.full
// RUN: FileCheck %s --check-prefix=REUSE < %t.full

// REUSE: simulation.design
// REUSE-NOT: hierarchy "top.copy{{[A-Za-z]+}}.$release_


// Calls run again on release, even if they always return the same value.
// Whole variable copies already wait for their inputs (10.6.2).
module top;
  int data, global_data, calls;

  function automatic int pure_sum(input int value);
    int sum;
    for (int i = 0; i < 4; i++)
      if (value[i]) sum += i;
    return sum + $clog2(value);
  endfunction
  function automatic int nested(input int value);
    return pure_sum(value) + 1;
  endfunction
  function automatic int fixed_rows(input int value);
    int rows[2][3], sum;
    foreach (rows[i, j]) rows[i][j] = value + i * j;
    foreach (rows[i]) sum += rows[i][2];
    return sum;
  endfunction
  function automatic int streamed(input int value);
    return int'({>>{value}});
  endfunction
  function automatic int reduced(input int value);
    int a[2];
    a[0] = value;
    a[1] = $size(a);
    return a.sum();
  endfunction
  function int assigned_first(input int value);
    int scaled;
    scaled = value * 2;
    assigned_first = scaled + 1;
  endfunction
  import "DPI-C" pure function int foreign_pure(input int value);
  function automatic int reads_global(input int value);
    return value + global_data;
  endfunction

  function int keeps_state(input int value);
    int sum;
    sum += value;
    return sum;
  endfunction
  function int keeps_result(input int value);
    if (value > 2) keeps_result = value;
  endfunction
  function automatic int writes_global(input int value);
    calls++;
    return value;
  endfunction
  function automatic int writes_in_loop(input int value);
    int row[2];
    foreach (row[i]) calls += i;
    return value;
  endfunction
  function automatic int queue_rows(input int value);
    int rows[$];
    rows.push_back(value);
    foreach (rows[i]) value += rows[i];
    return value;
  endfunction
  function automatic int locate(input int value);
    int a[2];
    a[0] = value;
    a[1] = 0;
    return a.find() with (item > 0).size();
  endfunction
  function automatic int dynamic_sum(const ref int value);
    int a[];
    a = new[1];
    a[0] = value;
    return a.sum();
  endfunction
  function automatic int covered(input bit value);
    priority case (value)
      0: return 1;
      1: return 2;
    endcase
  endfunction
  function automatic int overlap(input int value);
    unique case (value)
      0: return 1;
      0: return 2;
      default: return 3;
    endcase
  endfunction
  function automatic int reads_time(input int value);
    return value + $time;
  endfunction
  function automatic int recursive(input int value);
    if (value > 0) return other(value - 1);
    return $random;
  endfunction
  function automatic int other(input int value);
    return recursive(value - 1);
  endfunction
  function automatic int checked(input int value);
    unique if (value == 1) return 2;
    else if (value == 2) return 3;
  endfunction
  import "DPI-C" function int foreign(input int value);

  int sameA, sameB, sameC, copyData, sameE, sameF, sameG,
      sameH, sameI, sameJ, sameK, sameL, sameM, sameN, sameO, sameP, sameQ;
  assign sameA = nested(data);
  assign sameB = assigned_first(data);
  assign sameC = foreign_pure(data) + pure_sum(data);
  assign copyData = data;
  assign sameH = fixed_rows(data);
  assign sameJ = streamed(data);
  assign sameL = reduced(data);

  class box; endclass
  box src, copyHandle;
  int extQueue[$], copyQueue[$];
  assign copyQueue = extQueue;
  initial begin
    assign copyHandle = src;
    release copyHandle;
    release copyQueue;
  end
  function automatic int reads_ext_queue(input int value);
    return value + extQueue.size();
  endfunction

  int contGlobal, contState, contResult, contWrite, contTime, contRecursive,
      contOther, contChecked, contForeign, contLoop, contOverlap, contExtQueue;
  assign contGlobal = reads_global(data);
  assign contState = keeps_state(data);
  assign contResult = keeps_result(data);
  assign contWrite = writes_global(data);
  assign contTime = reads_time(data);
  assign contRecursive = recursive(data);
  assign contOther = other(data);
  assign contChecked = checked(data);
  assign contForeign = foreign(data);
  assign contLoop = writes_in_loop(data);
  assign contOverlap = overlap(data);
  assign sameN = queue_rows(data);
  assign contExtQueue = reads_ext_queue(data);

  int procWrite, procExtQueue;
  initial begin
    assign sameE = nested(data);
    assign sameF = reads_global(data);
    assign sameG = assigned_first(data);
    assign sameI = fixed_rows(data);
    assign sameK = streamed(data);
    assign sameM = reduced(data);
    assign sameO = locate(data);
    assign sameP = dynamic_sum(data);
    assign sameQ = covered(data[0]);
    assign procWrite = writes_global(data);
    assign procExtQueue = reads_ext_queue(data);
    release {sameA, sameB, sameC, copyData, sameE, sameF, sameG, sameH,
             sameI, sameJ, sameK, sameL, sameM, sameN, sameO, sameP, sameQ};
    release {contGlobal, contState, contResult, contWrite, contTime,
             contRecursive, contOther, contChecked, contForeign, contLoop,
             contOverlap, contExtQueue};
    release {procWrite, procExtQueue};
  end
endmodule

// CHECK-DAG: hierarchy "top.sameA.$release_epoch"
// CHECK-DAG: hierarchy "top.sameB.$release_epoch"
// CHECK-DAG: hierarchy "top.sameC.$release_epoch"
// CHECK-DAG: hierarchy "top.sameE.$release_epoch"
// CHECK-DAG: hierarchy "top.sameF.$release_epoch"
// CHECK-DAG: hierarchy "top.sameG.$release_epoch"
// CHECK-DAG: hierarchy "top.sameH.$release_epoch"
// CHECK-DAG: hierarchy "top.sameI.$release_epoch"
// CHECK-DAG: hierarchy "top.sameJ.$release_epoch"
// CHECK-DAG: hierarchy "top.sameK.$release_epoch"
// CHECK-DAG: hierarchy "top.sameL.$release_epoch"
// CHECK-DAG: hierarchy "top.sameM.$release_epoch"
// CHECK-DAG: hierarchy "top.sameN.$release_epoch"
// CHECK-DAG: hierarchy "top.sameO.$release_epoch"
// CHECK-DAG: hierarchy "top.sameP.$release_epoch"
// CHECK-DAG: hierarchy "top.sameQ.$release_epoch"
// CHECK-DAG: hierarchy "top.contGlobal.$release_epoch"
// CHECK-DAG: hierarchy "top.contState.$release_epoch"
// CHECK-DAG: hierarchy "top.contResult.$release_epoch"
// CHECK-DAG: hierarchy "top.contWrite.$release_epoch"
// CHECK-DAG: hierarchy "top.contTime.$release_epoch"
// CHECK-DAG: hierarchy "top.contRecursive.$release_epoch"
// CHECK-DAG: hierarchy "top.contOther.$release_epoch"
// CHECK-DAG: hierarchy "top.contChecked.$release_epoch"
// CHECK-DAG: hierarchy "top.contForeign.$release_epoch"
// CHECK-DAG: hierarchy "top.contLoop.$release_epoch"
// CHECK-DAG: hierarchy "top.contOverlap.$release_epoch"
// CHECK-DAG: hierarchy "top.contExtQueue.$release_epoch"
// CHECK-DAG: hierarchy "top.procWrite.$release_epoch"
// CHECK-DAG: hierarchy "top.procWrite.$release_owner"
// CHECK-DAG: hierarchy "top.procExtQueue.$release_epoch"
// CHECK-DAG: hierarchy "top.procExtQueue.$release_owner"

// VPI-DAG: hierarchy "top.contGlobal.$release_epoch"
// VPI-DAG: hierarchy "top.contExtQueue.$release_epoch"
// VPI-DAG: hierarchy "top.procWrite.$release_epoch"
// VPI-DAG: hierarchy "top.procWrite.$release_owner"
// VPI-DAG: hierarchy "top.procExtQueue.$release_epoch"
// VPI-DAG: hierarchy "top.procExtQueue.$release_owner"
