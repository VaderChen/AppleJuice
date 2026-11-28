# DXBC 允許同名的常數緩衝區綁在不同暫存器（NieR:Automata 的像素著色器有兩個 ParamBuffer，b1 與 b2）。
# D3D11 只依暫存器繫結；HLSLcc 原本以「名稱重複」拒絕整個著色器，因為輸出的 Metal 宣告以名稱命名。
# RDEF 解析時本來就依出現順序配對同名的繫結與緩衝區（alreadyBound），這裡記下配對到的繫結，
# 配對完成後把第二個起的同名緩衝區連同其繫結改成唯一名稱（<名稱>_x64dup<索引>），之後的重名檢查便不會觸發。
x64arm_hlslcc_patch(reflect.cpp
  [=[                    alreadyBound[cbufIndex] = 1;
                    break;
                }
            }
        }
    }
}]=]
  [=[                    alreadyBound[cbufIndex] = i + 1; // 記下配對到的繫結（非零即已配對）
                    break;
                }
            }
        }
        for (uint32_t later = 1; later < ui32NumConstantBuffers; ++later)
        {
            for (uint32_t earlier = 0; earlier < later; ++earlier)
            {
                if (psConstantBuffers[earlier].name != psConstantBuffers[later].name) continue;
                const std::string unique = psConstantBuffers[later].name + "_x64dup" + std::to_string(later);
                if (alreadyBound[later]) psResBindings[alreadyBound[later] - 1].name = unique;
                psConstantBuffers[later].name = unique;
                break;
            }
        }
    }
}]=])
