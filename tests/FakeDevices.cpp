// SPDX-License-Identifier: GPL-3.0-or-later
//
// DeviceManager.cpp with a list of drives that is made up: the tests never see a real drive.
#define enumerateDevices realEnumerateDevices
#define disksOfFile realDisksOfFile
#include "core/DeviceManager.cpp"
#undef enumerateDevices
#undef disksOfFile
#include "FakeDevices.h"

QList<isolx::DeviceInfo> g_devices;
int g_hiddenDevices = 0;

namespace isolx {

QList<DeviceInfo> enumerateDevices(const EnumerateOptions&, int* hidden)
{
	if (hidden)
		*hidden = g_hiddenDevices;
	return g_devices;
}

QSet<QString> disksOfFile(const QString& path)
{
	return path.contains("on-target") ? QSet<QString>{ "sdb" } : QSet<QString>{};
}

}  // namespace isolx
