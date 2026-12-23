struct SurfaceConstants {
    uint packets, groups, iteration, points;
    uint period, warmup, motion, links;
    uint lampRays, movingOnly, sunMotion, sunHistory;
    uint stationary, firstMobile, motionCells;
};
[[vk::push_constant]] ConstantBuffer<SurfaceConstants> update;
