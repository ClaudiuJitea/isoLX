/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c: CreateUnattendXml)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Unattend.h"

#include <QLocale>
#include <QTimeZone>

namespace isolx {

namespace {

const char* const kBypassName[] = { "BypassTPMCheck", "BypassSecureBootCheck", "BypassRAMCheck" };
const char* const kXmlArchNames[] = { "x86", "amd64", "arm", "arm64" };
const char* const kUnallowedAccountNames[] = {
	// From https://learn.microsoft.com/en-us/archive/technet-wiki/13813.localized-names-for-administrator-account-in-windows
	"Administrator", "Järjestelmänvalvoja", "Administrateur", "Rendszergazda", "Administrador", "Администратор", "Administratör",
	"Guest", "DefaultAccount", "WDAGUtilityAccount", "HelpAssistant", "KRBTGT", "Local", "NONE", "SYSTEM"
};
const char kUsernameInvalidChars[] = "/\\[]:;|=,+*?<>%@&\"";
constexpr int kMaxUsernameLength = 128;

QString component(const char* name, const char* arch)
{
	return QStringLiteral("    <component name=\"%1\" processorArchitecture=\"%2\" language=\"neutral\" "
		"xmlns:wcm=\"http://schemas.microsoft.com/WMIConfig/2002/State\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
		"publicKeyToken=\"31bf3856ad364e35\" versionScope=\"nonSxS\">\n").arg(QLatin1String(name), QLatin1String(arch));
}

QString languageTag(const QLocale& l)
{
	return l.name().replace('_', '-');
}

}  // namespace

RegionalSettings hostRegionalSettings()
{
	RegionalSettings r;
	// Windows uses its own time zone names: map the IANA id through CLDR (Qt's table)
	const QByteArray iana = QTimeZone::systemTimeZoneId();
	const QByteArray win = QTimeZone::ianaIdToWindowsId(iana);
	if (!win.isEmpty())
		r.timeZone = QString::fromLatin1(win);
	const QLocale sys = QLocale::system();
	r.systemLocale = r.userLocale = r.uiLanguage = r.inputLocale = languageTag(sys);
	const QStringList ui = sys.uiLanguages();
	if (!ui.isEmpty())
		r.uiLanguage = QString(ui.first()).replace('_', '-');
	if (r.uiLanguage == "C" || r.uiLanguage.isEmpty())
		r.uiLanguage = QStringLiteral("en-US");
	if (r.systemLocale == "C") {
		r.systemLocale = r.userLocale = r.inputLocale = QStringLiteral("en-US");
	}
	return r;
}

int unattendArch(const ImageReport& img)
{
	// _log2(img_report.has_efi >> 1)
	const unsigned v = img.hasEfi >> 1;
	if (v == 0)
		return 0;
	int log = 0;
	while ((v >> (log + 1)) != 0)
		log++;
	return log;
}

QString sanitizeUsername(const QString& name, QString* warning)
{
	QString u = name.trimmed().left(kMaxUsernameLength - 1);
	warning->clear();
	for (const char* bad : kUnallowedAccountNames) {
		if (u.compare(QString::fromUtf8(bad), Qt::CaseInsensitive) == 0) {
			*warning = QStringLiteral("WARNING: '%1' is not allowed as local account name - Option ignored").arg(u);
			return QString();
		}
	}
	if (u.isEmpty())
		return u;
	const QString org = u;
	for (QChar& c : u)
		if (c.unicode() < 0x80 && strchr(kUsernameInvalidChars, c.toLatin1()) != nullptr && c.unicode() != 0)
			c = '_';
	if (u != org)
		*warning = QStringLiteral("WARNING: Local account name '%1' contained unallowed characters and has been sanitized").arg(org);
	return u;
}

QByteArray createUnattendXml(const UnattendOptions& o, QStringList* log)
{
	const int flags = o.flags;
	if (o.arch < 1 || o.arch > 4 || flags == 0) {
		log->append("Note: No Windows User Experience options selected");
		return {};
	}
	const char* arch = kXmlArchNames[o.arch - 1];
	QString x;
	QStringList commands;
	auto out = [&x](const QString& s) { x += s; };

	log->append("Selected Windows User Experience options:");
	out("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
	out("<unattend xmlns=\"urn:schemas-microsoft-com:unattend\">\n");

	if (flags & UNATTEND_WINPE_SETUP_MASK) {
		out("  <settings pass=\"windowsPE\">\n");
		out(component("Microsoft-Windows-Setup", arch));
		// WinPE will complain if we don't provide a product key. *Any* product key.
		out("      <UserData>\n");
		out("        <AcceptEula>true</AcceptEula>\n");
		out("        <ProductKey>\n");
		out("          <Key />\n");
		out("        </ProductKey>\n");
		out("      </UserData>\n");
		if (flags & UNATTEND_SILENT_INSTALL) {
			log->append("• ⚠Silent Install⚠");
			// Automatically partition the disk and set the installation target. The label
			// assignment on DiskID 1 makes setup show the disk selection screen when there
			// is more than one disk besides the installation media (see Rufus issue #2960).
			out("      <DiskConfiguration>\n");
			out("        <WillShowUI>OnError</WillShowUI>\n");
			if (flags & UNATTEND_DISABLE_BITLOCKER)
				out("        <DisableEncryptedDiskProvisioning>true</DisableEncryptedDiskProvisioning>\n");
			out("        <Disk wcm:action=\"modify\">\n");
			out("          <DiskID>1</DiskID> \n");
			out("          <ModifyPartitions>\n");
			out("            <ModifyPartition wcm:action=\"modify\">\n");
			out("              <Order>1</Order>\n");
			out("              <PartitionID>2</PartitionID>\n");
			out("              <Label>RUFUS_BOOT</Label>\n");
			out("            </ModifyPartition>\n");
			out("          </ModifyPartitions>\n");
			out("        </Disk>\n");
			out("        <Disk wcm:action=\"add\">\n");
			out("          <DiskID>0</DiskID> \n");
			out("          <WillWipeDisk>true</WillWipeDisk> \n");
			out("          <CreatePartitions>\n");
			out("            <CreatePartition wcm:action=\"add\">\n");
			out("              <Order>1</Order>\n");
			out("              <Type>EFI</Type>\n");
			out("              <Size>260</Size>\n");
			out("            </CreatePartition>\n");
			out("            <CreatePartition wcm:action=\"add\">\n");
			out("              <Order>2</Order>\n");
			out("              <Type>MSR</Type>\n");
			out("              <Size>16</Size>\n");
			out("            </CreatePartition>\n");
			out("            <CreatePartition wcm:action=\"add\">\n");
			out("              <Order>3</Order>\n");
			out("              <Type>Primary</Type>\n");
			out("              <Extend>true</Extend>\n");
			out("            </CreatePartition>\n");
			out("          </CreatePartitions>\n");
			out("          <ModifyPartitions>\n");
			out("            <ModifyPartition wcm:action=\"add\">\n");
			out("              <Order>1</Order>\n");
			out("              <PartitionID>1</PartitionID>\n");
			out("              <Label>EFI</Label>\n");
			out("              <Format>FAT32</Format>\n");
			out("            </ModifyPartition>\n");
			out("            <ModifyPartition wcm:action=\"add\">\n");
			out("              <Order>2</Order>\n");
			out("              <PartitionID>3</PartitionID>\n");
			out("              <Label>Windows</Label>\n");
			out("              <Letter>C</Letter>\n");
			out("              <Format>NTFS</Format>\n");
			out("            </ModifyPartition>\n");
			out("          </ModifyPartitions>\n");
			out("        </Disk>\n");
			out("      </DiskConfiguration>\n");
			out("      <ImageInstall>\n");
			out("        <OSImage>\n");
			out("          <WillShowUI>OnError</WillShowUI>\n");
			out("          <InstallFrom>\n");
			out("            <MetaData wcm:action=\"add\">\n");
			out("              <Key>/IMAGE/INDEX</Key>\n");
			out(QStringLiteral("              <Value>%1</Value>\n").arg(o.editionIndex));
			out("            </MetaData>\n");
			out("          </InstallFrom>\n");
			out("          <InstallTo>\n");
			out("            <DiskID>0</DiskID>\n");
			out("            <PartitionID>3</PartitionID>\n");
			out("          </InstallTo>\n");
			out("        </OSImage>\n");
			out("      </ImageInstall>\n");
		}
		if (flags & UNATTEND_SECUREBOOT_TPM_MINRAM) {
			// Rufus first tries to write these keys into boot.wim's offline registry and only
			// uses this section as a fallback. isoLX can't edit Windows registry hives, so it
			// always uses this section (setup briefly shows a command prompt window).
			log->append("• Bypass SB/TPM/RAM");
			int order = 1;
			out("      <RunSynchronous>\n");
			for (const char* name : kBypassName) {
				out("        <RunSynchronousCommand wcm:action=\"add\">\n");
				out(QStringLiteral("          <Order>%1</Order>\n").arg(order++));
				out(QStringLiteral("          <Path>reg add HKLM\\SYSTEM\\Setup\\LabConfig /v %1 /t REG_DWORD /d 1 /f</Path>\n")
					.arg(QLatin1String(name)));
				out("        </RunSynchronousCommand>\n");
			}
			out("      </RunSynchronous>\n");
		}
		out("    </component>\n");
		if (flags & UNATTEND_SILENT_INSTALL) {
			out(component("Microsoft-Windows-International-Core-WinPE", arch));
			// The language of the <LANGUAGE> tag of the boot.wim setup image
			out(QStringLiteral("      <UILanguage>%1</UILanguage>\n").arg(o.setupLanguage));
			out("    </component>\n");
		}
		out("  </settings>\n");
	}

	// Without dism to apply the offlineServicing pass below, a Windows To Go drive may still need this
	const bool sanPolicy = (flags & UNATTEND_WINDOWS_TO_GO) && (flags & UNATTEND_OFFLINE_INTERNAL_DRIVES);
	if ((flags & UNATTEND_SPECIALIZE_DEPLOYMENT_MASK) || sanPolicy) {
		out("  <settings pass=\"specialize\">\n");
		out(component("Microsoft-Windows-Deployment", arch));
		// From https://github.com/AveYo/MediaCreationTool.bat/blob/main/bypass11/AutoUnattend.xml
		// NB: This is INCOMPATIBLE with S-Mode below
		if (flags & UNATTEND_NO_ONLINE_ACCOUNT) {
			commands << "reg add \"HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\OOBE\" /v BypassNRO /t REG_DWORD /d 1 /f";
			log->append("• Bypass online account requirement");
		}
		if (flags & UNATTEND_QOL_ENHANCEMENTS) {
			log->append("• QoL: Disable OneDrive and Outlook by default");
			commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\OneDrive\" /v DisableFileSyncNGSC /t REG_DWORD /d 1 /f";
			commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
				"\"Remove-Item -Path $env:SystemRoot\\System32\\OneDriveSetup.exe -Force -Confirm:$false; "
				"Remove-Item -Path $env:SystemRoot\\SysWOW64\\OneDriveSetup.exe -Force -Confirm:$false;\"";
			commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
				"\"Get-AppxProvisionedPackage -Online | Where-Object {$_.PackageName -like '*Outlook*'} |"
				" Remove-AppxProvisionedPackage -Online\"";
			commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
				"\"Get-AppxPackage -AllUsers *Outlook* | Remove-AppxPackage -AllUsers\"";
			commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
				"\"Get-AppxProvisionedPackage -Online | Where-Object {$_.PackageName -like '*Teams*'} |"
				" Remove-AppxProvisionedPackage -Online\"";
			commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
				"\"Get-AppxPackage -AllUsers *Teams* | Remove-AppxPackage -AllUsers\"";
		}
		if (sanPolicy)
			commands << "reg add \"HKLM\\SYSTEM\\CurrentControlSet\\Services\\partmgr\\Parameters\" /v SanPolicy /t REG_DWORD /d 4 /f";
		for (int i = 0; i < commands.size(); i++) {
			if (i == 0)
				out("      <RunSynchronous>\n");
			out("        <RunSynchronousCommand wcm:action=\"add\">\n");
			out(QStringLiteral("          <Order>%1</Order>\n").arg(i + 1));
			out(QStringLiteral("          <Path>%1</Path>\n").arg(commands[i]));
			out("        </RunSynchronousCommand>\n");
			if (i == commands.size() - 1)
				out("      </RunSynchronous>\n");
		}
		out("    </component>\n");
		out("  </settings>\n");
		commands.clear();
	}

	if (flags & UNATTEND_OOBE_MASK) {
		out("  <settings pass=\"oobeSystem\">\n");
		if (flags & UNATTEND_OOBE_SHELL_SETUP_MASK) {
			out(component("Microsoft-Windows-Shell-Setup", arch));
			if (flags & (UNATTEND_NO_DATA_COLLECTION | UNATTEND_SILENT_INSTALL)) {
				log->append("• Disable data collection");
				out("      <OOBE>\n");
				out("        <HideEULAPage>true</HideEULAPage>\n");
				out("        <ProtectYourPC>3</ProtectYourPC>\n");
				// Without these, "Let's connect you to a network" can appear in silent installs
				if (flags & UNATTEND_SILENT_INSTALL) {
					out("        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>\n");
					out("        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>\n");
				}
				out("      </OOBE>\n");
			}
			if (flags & UNATTEND_DUPLICATE_LOCALE) {
				if (o.regional.timeZone.isEmpty())
					log->append("WARNING: Could not retrieve current timezone");
				else
					out(QStringLiteral("      <TimeZone>%1</TimeZone>\n").arg(o.regional.timeZone));
			}
			if (flags & UNATTEND_SET_USER) {
				QString warning;
				const QString user = sanitizeUsername(o.username, &warning);
				if (!warning.isEmpty())
					log->append(warning);
				if (!user.isEmpty()) {
					log->append(QStringLiteral("• Use '%1' for local account name").arg(user));
					// A local account makes Windows 11 22H2+ skip the MSA screen even when online
					out("      <UserAccounts>\n");
					out("        <LocalAccounts>\n");
					out("          <LocalAccount wcm:action=\"add\">\n");
					out(QStringLiteral("            <Name>%1</Name>\n").arg(user));
					out(QStringLiteral("            <DisplayName>%1</DisplayName>\n").arg(user));
					out("            <Group>Administrators;Power Users</Group>\n");
					// An empty password: the Base64 of the UTF-16 string "Password"
					out("            <Password>\n");
					out("              <Value>UABhAHMAcwB3AG8AcgBkAA==</Value>\n");
					out("              <PlainText>false</PlainText>\n");
					out("            </Password>\n");
					out("          </LocalAccount>\n");
					out("        </LocalAccounts>\n");
					out("      </UserAccounts>\n");
					// The blank password must be changed at next logon
					commands << QStringLiteral("net user \"%1\" /logonpasswordchg:yes").arg(user);
					commands << "net accounts /maxpwage:unlimited";
				}
			}
			if (flags & UNATTEND_APPLY_SKUSIPOLICY) {
				log->append("• Apply SkuSiPolicy.p7b");
				commands << "cmd /c mountvol S: /S &amp;&amp; "
					"copy %WINDIR%\\system32\\SecureBootUpdates\\SkuSiPolicy.p7b S:\\EFI\\Microsoft\\Boot &amp;&amp; "
					"mountvol S: /D";
			}
			if (flags & UNATTEND_QOL_ENHANCEMENTS) {
				log->append("• QoL: Disable Fast Startup, Copilot, Recommendations, News and Teams by default");
				commands << "reg add \"HKLM\\System\\CurrentControlSet\\Control\\Session Manager\\Power\" "
					"/v HiberbootEnabled /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced\" "
					"/v ShowCopilotButton /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\WindowsCopilot\" "
					"/v TurnOffWindowsCopilot /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Search\" "
					"/v SearchboxTaskbarMode /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Search\" "
					"/v SearchboxTaskbarModeCache /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\CloudContent\" "
					"/v DisableWindowsConsumerFeatures /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager\" "
					"/v SystemPaneSuggestionsEnabled /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKCU\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Search\" "
					"/v BingSearchEnabled /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\Device Metadata\" "
					"/v PreventDeviceMetadataFromNetwork /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Dsh\" "
					"/v AllowNewsAndInterests /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\Windows Feeds\" "
					"/v EnableFeeds /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Communications\" "
					"/v ConfigureChatAutoInstall /t REG_DWORD /d 0 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Windows\\CloudContent\" "
					"/v DisableCloudOptimizedContent /t REG_DWORD /d 1 /f";
				commands << "reg add \"HKLM\\Software\\Policies\\Microsoft\\Edge\" "
					"/v HideFirstRunExperience /t REG_DWORD /d 1 /f";
				log->append("• QoL: More pins for the Start Menu and enable useful shortcuts");
				commands << "reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced\" "
					"/v Start_Layout /t REG_DWORD /d 1 /f";
				commands << "PowerShell -NonInteractive -WindowStyle Hidden -Command "
					"\"Set-ItemProperty -Path 'Registry::HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Start' "
					"-Name 'VisiblePlaces' -Value $([convert]::FromBase64String('ztU0LVr6Q0WC8iLm6vd3PC+zZ+PeiVVDv85h83sYqTe8JIo"
					"UDNaJQqCAbtm7okiCRIF1/g0IrkKL2jTtl7ZjlEqwvXRK+WhPi9ZDmAcdqLyGCHNSqlFDQp97J3ZYRlnU')) -Type 'Binary'\"";
				log->append("• QoL: Restore classic context menu");
				commands << "reg add \"HKCU\\Software\\Classes\\CLSID\\{86ca1aa0-34aa-4e8b-a509-50c905bae2a2}\\InprocServer32\" "
					"/ve /t REG_SZ /d \"\" /f";
			}
			for (int i = 0; i < commands.size(); i++) {
				if (i == 0)
					out("      <FirstLogonCommands>\n");
				out("        <SynchronousCommand wcm:action=\"add\">\n");
				out(QStringLiteral("          <Order>%1</Order>\n").arg(i + 1));
				out(QStringLiteral("          <CommandLine>%1</CommandLine>\n").arg(commands[i]));
				out("        </SynchronousCommand>\n");
				if (i == commands.size() - 1)
					out("      </FirstLogonCommands>\n");
			}
			out("    </component>\n");
			commands.clear();
		}
		if (flags & UNATTEND_OOBE_INTERNATIONAL_MASK) {
			log->append("• Use the same regional options as this user's");
			const RegionalSettings& r = o.regional;
			out(component("Microsoft-Windows-International-Core", arch));
			out(QStringLiteral("      <InputLocale>%1</InputLocale>\n").arg(r.inputLocale));
			out(QStringLiteral("      <SystemLocale>%1</SystemLocale>\n").arg(r.systemLocale));
			out(QStringLiteral("      <UserLocale>%1</UserLocale>\n").arg(r.userLocale));
			out(QStringLiteral("      <UILanguage>%1</UILanguage>\n").arg(r.uiLanguage));
			out(QStringLiteral("      <UILanguageFallback>%1</UILanguageFallback>\n").arg(r.uiLanguageFallback));
			out("    </component>\n");
		}
		if (flags & UNATTEND_DISABLE_BITLOCKER) {
			log->append("• Disable BitLocker");
			out(component("Microsoft-Windows-SecureStartup-FilterDriver", arch));
			out("      <PreventDeviceEncryption>true</PreventDeviceEncryption>\n");
			out("    </component>\n");
			out(component("Microsoft-Windows-EnhancedStorage-Adm", arch));
			out("      <TCGSecurityActivationDisabled>1</TCGSecurityActivationDisabled>\n");
			out("    </component>\n");
		}
		out("  </settings>\n");
	}

	if (flags & UNATTEND_OFFLINE_SERVICING_MASK) {
		out("  <settings pass=\"offlineServicing\">\n");
		if (flags & UNATTEND_OFFLINE_INTERNAL_DRIVES) {
			log->append("• Set internal drives offline");
			out(component("Microsoft-Windows-PartitionManager", arch));
			out("      <SanPolicy>4</SanPolicy>\n");
			out("    </component>\n");
		}
		if (flags & UNATTEND_FORCE_S_MODE) {
			log->append("• Enforce S Mode");
			out(component("Microsoft-Windows-CodeIntegrity", arch));
			out("      <SkuPolicyRequired>1</SkuPolicyRequired>\n");
			out("    </component>\n");
		}
		out("  </settings>\n");
	}

	if (flags & UNATTEND_USE_MS2023_BOOTLOADERS)
		log->append("• Use 'Windows CA 2023' signed bootloaders");

	out("</unattend>\n");
	return x.toUtf8();
}

}  // namespace isolx
