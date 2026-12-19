<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-pon-bridge

**Airoha AN7581/AN7583（Taurus）专用轻量级 PON L2 硬件桥接助手**

为**未安装完整 `luci-app-airoha-multiwan` 套件**的 OpenWrt / ImmortalWrt 固件提供开箱即用、零踩坑的 LuCI 图形化桥接配置界面，自动满足 Airoha AN7581/AN7583 内核 PPE 二层硬件桥接卸载的全部前提条件，让 2.5G / 10G 桥接吞吐全程跑在硬件流表（0% CPU 占用）。

---

## ✨ 核心能力

1. **全国通用一键场景预设 + VLAN 来源识别**：
   - 自动解析 `/sys/bus/platform/devices/*.pon/data_path` 中局端 OLT 通过 OMCI 下发的业务 VLAN（标注 `OLT OMCI`），同时辅助提取本机已有 `/etc/config/network` 中的 `pon0.<VID>`（标注 `本机 <接口>`）；
   - **零硬编码地区 VLAN**：点击需要 VLAN 的预设会弹出确认框核对当地运营商 VLAN 与目标网口；「全透明透传」全国通用一键载入；
   - 内置 4 套场景预设（自动优先选择 2.5G 等最高速 LAN 口）：
     - **宽带纯桥接**（当地宽带 VLAN 去标签直出给主路由拨号，保留其余网口在 `br-lan`）
     - **全透明透传**（`pon0` 裸口全 VLAN 透传给主路由，自动停用冲突的 `pon0` / `pon0.*` 原生接口）
     - **宽带 + IPTV 单线复用**（同一物理口去标签宽带 + 带标签 IPTV）
     - **宽带 + 独立 IPTV 口**（宽带与 IPTV 分口桥接，自动保留管理口防失联）
2. **自动满足 Airoha AN7581/AN7583 硬件桥接门控（零手动改防火墙踩坑）**：
   - 自动创建 `vlan_filtering=0` 托管网桥 `br-pb_<id>` 与 `proto='none'` 接口 `pb_<id>`；
   - 自动将所有 `pb_<id>` 写入防火墙 `wan` 区域，并开启 `flow_offloading='1'` + `flow_offloading_hw='1'`，确保 `firewall4` 把 `pon0` 与桥接 `lanX` 同时加入硬件流表（满足驱动 `airoha_ppe_offload()` 对 `port->bindings > 0` 的双端要求）；
   - 勾选 IPTV IGMP 侦听时，自动开启 `igmp_snooping='1'` 并通过开机脚本 / 热插拔自动写入驱动参数 `/sys/module/rtl9617c_ni/parameters/IGMP snooping`。
3. **防失联 & 防冲突 & 一键回滚**：
   - **防失联保护**：默认禁止移空 `br-lan` 中的全部管理网口；
   - **生态互斥检查**：检测已启用的 `luci-app-airoha-multiwan`、`luci-app-rtl9617c-iptv-v2` 及手动创建的冲突网桥/VLAN 设备；
   - **原生 WAN 自动避让与快照回滚**：首次启用前自动将原始 `br-lan` 端口、防火墙设置和冲突的默认 `wan/wan6` 备份至 `/etc/airoha-pon-bridge/snapshot.json`，随时可点「一键恢复原状」无损还原。
4. **实时硬件卸载诊断面板**：
   - 实时展示 `pon0` / `lan1..lan4` 是否进入硬件流表（`FT` 徽章）、PPE `bindings` / `pon_attached`、`mcast_hw` 状态、每条桥接是「硬件桥接就绪」还是「CPU 软转发回退」（含缺失端口原因），以及实时 PPE 硬件桥接流表（`in → out` / MAC / `DeepQ` / `Mcast MCE`）。

---

## 📦 安装与位置

- 在 `make menuconfig` 中选择：`LuCI → 3. Applications → luci-app-airoha-pon-bridge`（默认不勾选，可独立热装热卸）。
- 安装后在 LuCI 菜单访问：**网络 → PON 硬件桥接（Network → PON L2 Bridge）**；若系统安装了 `luci-app-airoha-pon`，也会同步显示在 **ONU → PON 硬件桥接**。
- 与上游文件零冲突，仅使用独立配置文件 `/etc/config/airoha_pon_bridge` 与独立进程内 `rpcd` ucode 插件 `luci.airoha-pon-bridge`。

---

## ⚠️ 注意事项

- 如果你已经安装并启用了 **`luci-app-airoha-multiwan`**，建议直接在多 WAN 插件里管理混合路由/桥接，不要同时启用本插件（本插件也会自动拦截并发冲突）。
- 当局端 OLT 通过 OMCI 下发了 DSCP 映射 Pbit（`unmarked=1`）时，面板会自动给出提示：上行桥接流会安全回退 CPU 处理，下行仍保持 PPE 硬件卸载。
