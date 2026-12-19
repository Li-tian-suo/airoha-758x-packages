<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-status-temp

Non-intrusive LuCI Status Overview plugin that inserts a live `Temperature` row
(SoC thermal zones + hwmon sensors + optical BOSA DDM when present) and exposes
`luci.airoha-system` (`status`, `caps`) for Airoha AN7581/AN7583 boards
(`gemtek,xg2010g`, `gemtek,w1700k-ubi`, `h3c,hm2004-du`).
