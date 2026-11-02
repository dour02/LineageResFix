package com.yomifix.zygisk;

/**
 * LSPlant 的 hook 回调：被 hook 的方法直接返回 false。
 *
 * 用于 LineageOS 的 Camera.shouldExposeAuxCamera() 和 SurfaceUtils.isPrivilegedApp()：
 * 它们会读取 Lineage 资源，而资源已被本模块移除，调用原方法必然抛 Resources$NotFoundException。
 * 返回 false 即按普通第三方应用处理（只暴露前两个摄像头、非特权应用）。
 *
 * 签名必须是 public Object callback(Object[] args)。
 */
public final class ReturnFalse {
    public Object callback(Object[] args) {
        return Boolean.FALSE;
    }
}
