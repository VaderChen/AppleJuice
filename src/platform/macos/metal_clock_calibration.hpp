#pragma once
#include "../../services/adapter_clock.hpp"
#include "../../services/monotonic_clock.hpp"
#import <Metal/Metal.h>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

namespace x64arm {
struct MetalClockPair { MTLTimestamp cpu{},gpu{}; };

inline std::optional<MetalClockPair> metal_clock_pair(id<MTLDevice> device){
    if(!device || ![device respondsToSelector:@selector(sampleTimestamps:gpuTimestamp:)])return std::nullopt;
    MetalClockPair pair;
    [device sampleTimestamps:&pair.cpu gpuTimestamp:&pair.gpu];
    if(!pair.cpu || !pair.gpu)return std::nullopt;
    return pair;
}

inline std::optional<AdapterClockCalibration> calibrate_metal_clock(id<MTLDevice> device){
    struct Sample { MetalClockPair pair; std::uint64_t mach, qpc; };
    const auto read=[&]() -> std::optional<Sample> {
        const auto before=mach_absolute_time(),start=detail::monotonic_ticks();
        const auto pair=metal_clock_pair(device);
        const auto end=detail::monotonic_ticks(),after=mach_absolute_time();
        if(!pair)return std::nullopt;
        return Sample{*pair,before+(after-before)/2,start+(end-start)/2};
    };
    struct Calibration {
        std::mutex mutex;
        std::uint64_t device{},frequency{};
        Sample anchor{};
    };
    static Calibration saved;
    if(!device)return std::nullopt;
    std::lock_guard lock(saved.mutex);
    auto current=read();
    if(!current)return std::nullopt;
    const auto registry=device.registryID;
    if(saved.device!=registry || !saved.frequency || current->pair.gpu<saved.anchor.pair.gpu ||
       current->pair.cpu<saved.anchor.pair.cpu){
        saved.device=registry;saved.frequency=0;saved.anchor=*current;
        // 第一次讀取或裝置重新計時才建立基準，其餘呼叫只取一對硬體時間戳。
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        current=read();
        if(!current)return std::nullopt;
    }
    if(!saved.frequency || current->qpc-saved.anchor.qpc>=1000000){
        if(current->pair.gpu<=saved.anchor.pair.gpu || current->pair.cpu<=saved.anchor.pair.cpu ||
           current->mach<=saved.anchor.mach)return std::nullopt;
        mach_timebase_info_data_t timebase{};
        if(mach_timebase_info(&timebase)!=KERN_SUCCESS || !timebase.denom || !timebase.numer)return std::nullopt;
        const long double ns_per_mach=static_cast<long double>(timebase.numer)/timebase.denom;
        const long double reference=static_cast<long double>(current->mach-saved.anchor.mach)*ns_per_mach;
        const auto cpu=static_cast<long double>(current->pair.cpu-saved.anchor.pair.cpu);
        // Metal 的 CPU 戳記依系統採 ns 或 Mach tick。以同一段 uptime 判別單位，
        // 頻率比再使用裝置同時取到的 CPU／GPU 值，排除呼叫本身的延遲。
        const auto ns=std::abs(cpu-reference)<=std::abs(cpu*ns_per_mach-reference)?cpu:cpu*ns_per_mach;
        const auto gpu=static_cast<long double>(current->pair.gpu-saved.anchor.pair.gpu);
        const long double hz=gpu*1000000000.0L/ns;
        if(!std::isfinite(hz) || hz<1 || hz>=static_cast<long double>(UINT64_MAX))return std::nullopt;
        saved.frequency=static_cast<std::uint64_t>(hz+0.5L);
        saved.anchor=*current;
    }
    return AdapterClockCalibration{saved.frequency,current->pair.gpu,current->qpc};
}
}
