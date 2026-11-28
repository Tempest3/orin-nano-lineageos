/*
   Copyright (c) 2013, The Linux Foundation. All rights reserved.
   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions are
   met:
    * Redistributions of source code must retain the above copyright
      notice, this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above
      copyright notice, this list of conditions and the following
      disclaimer in the documentation and/or other materials provided
      with the distribution.
    * Neither the name of The Linux Foundation nor the names of its
      contributors may be used to endorse or promote products derived
      from this software without specific prior written permission.
   THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
   WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
   ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
   BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
   CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
   SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
   BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
   WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
   OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
   IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// orin-lineage: copy of device/nvidia/concord/init/init_concord.cpp, Orin Nano (p3767-0003/4/5) rows only.
#include "init_tegra.h"

#include <map>

void recovery_set_usb_product_ids(tegra_init *ti)
{
	std::map<std::string, std::string> mCommonUsbIds, mDeviceUsbIds;

	mCommonUsbIds["ro.recovery.usb.vid"]     = "0955";
	mCommonUsbIds["ro.recovery.usb.adb.pid"] = "7104";

	mDeviceUsbIds["ro.recovery.usb.fastboot.pid"] = "7100";

	for (auto const& id : mDeviceUsbIds)
		ti->property_set(id.first, id.second);

	for (auto const& id : mCommonUsbIds)
		ti->property_set(id.first, id.second);
}

void vendor_set_usb_product_ids(tegra_init *ti)
{
	std::map<std::string, std::string> mCommonUsbIds, mDeviceUsbIds;

	mCommonUsbIds["ro.vendor.usb.vid"]                            = "0955";
	mCommonUsbIds["ro.vendor.usb.pid.adb"]                        = "7104";
	mCommonUsbIds["ro.vendor.usb.pid.accessory"]                  = "EE0A";
	mCommonUsbIds["ro.vendor.usb.pid.accessory.adb"]              = "7105";
	mCommonUsbIds["ro.vendor.usb.pid.accessory.audio_source"]     = "EE0C";
	mCommonUsbIds["ro.vendor.usb.pid.accessory.audio_source.adb"] = "EE0D";
	mCommonUsbIds["ro.vendor.usb.pid.audio_source"]               = "EE0B";
	mCommonUsbIds["ro.vendor.usb.pid.audio_source.adb"]           = "7106";
	mCommonUsbIds["ro.vendor.usb.pid.ncm"]                        = "7107";
	mCommonUsbIds["ro.vendor.usb.pid.ncm.adb"]                    = "7108";
	mCommonUsbIds["ro.vendor.usb.pid.midi"]                       = "7109";
	mCommonUsbIds["ro.vendor.usb.pid.midi.adb"]                   = "710A";
	mCommonUsbIds["ro.vendor.usb.pid.uvc"]                        = "710B";
	mCommonUsbIds["ro.vendor.usb.pid.uvc.adb"]                    = "710C";

	mDeviceUsbIds["ro.vendor.usb.pid.mtp"]                        = "EE02";
	mDeviceUsbIds["ro.vendor.usb.pid.mtp.adb"]                    = "EE03";
	mDeviceUsbIds["ro.vendor.usb.pid.ptp"]                        = "EE04";
	mDeviceUsbIds["ro.vendor.usb.pid.ptp.adb"]                    = "EE05";
	mDeviceUsbIds["ro.vendor.usb.pid.rndis"]                      = "EE08";
	mDeviceUsbIds["ro.vendor.usb.pid.rndis.adb"]                  = "EE09";

	for (auto const& id : mDeviceUsbIds)
		ti->property_set(id.first, id.second);

	for (auto const& id : mCommonUsbIds)
		ti->property_set(id.first, id.second);
}

void vendor_set_nvpmodel(tegra_init *ti)
{
	if (ti->is_model(3701, 0) || ti->is_model(3701, 5)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3701_0000.conf");
	} else if (ti->is_model(3701, 4)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3701_0004.conf");
	} else if (ti->is_model(3767, 0) || ti->is_model(3767, 2)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3767_0000_super.conf");
	} else if (ti->is_model(3767, 1)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3767_0001_super.conf");
	} else if (ti->is_model(3767, 3) || ti->is_model(3767, 5)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3767_0003_super.conf");
	} else if (ti->is_model(3767, 4)) {
		ti->property_set("ro.vendor.lineage.tegra.nvpmodel.config", "/odm/etc/nvpmodel_p3767_0004_super.conf");
	}
}

void vendor_load_properties()
{
		// device     name     hardware   model              id     sku api dpi
	std::vector<tegra_init::devices> devices = {
		{ "arvala",  "kryze", "arvala",  "Jetson Orin Nano", 3767,   3, 28, 320 }, /* 8GB */
		{ "arvala",  "fett",  "arvala",  "Jetson Orin Nano", 3767,   4, 28, 320 }, /* 4GB */
		{ "arvala",  "kryze", "arvala",  "Jetson Orin Nano", 3767,   5, 28, 320 }, /* 8GB + SD */
	};
	tegra_init::build_version tav = { "11", "RQ1A.210105.003", "7825230_4040.2147" };

	tegra_init ti(devices);
	ti.set_properties();
	ti.set_fingerprints(tav);

	if (ti.recovery_context()) {
		recovery_set_usb_product_ids(&ti);

		ti.property_set("ro.product.vendor.model", ti.property_get("ro.product.model"));
		ti.property_set("ro.product.vendor.manufacturer", ti.property_get("ro.product.manufacturer"));
		ti.property_set("ro.recovery.batteryless", "true");
	}

	if (ti.vendor_context()) {
		vendor_set_usb_product_ids(&ti);

		vendor_set_nvpmodel(&ti);

		if (ti.is_model(3701, 0) || ti.is_model(3701, 5))
			ti.property_set("vendor.powerhal.config", "powerhint.rau.json");
	}
}
