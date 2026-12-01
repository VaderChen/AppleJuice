#pragma once

// 客體與宿主共用的精確運算，輸入、輸出皆為 Windows 浮點字陣列。
enum class StlExpansionOp : unsigned { Round, Add, Subtract, Multiply, Reciprocal, SquareRoot, DecimalScale };
