/*
  WebSettings.cpp - Settings and Commands for Grbl_ESP32's interface
  to ESP3D_WebUI.  Code snippets extracted from commands.cpp in the
  old WebUI interface code are presented via the Settings class.

  Copyright (c) 2020 Mitch Bradley
  Copyright (c) 2014 Luc Lebosse. All rights reserved.

  Grbl is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Grbl is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with Grbl.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "../Grbl.h"

#include <FS.h>

#include "ESPResponse.h"
#include <string.h>

namespace WebUI {
    static ESPResponseStream* espresponse;
}

Error WebCommand::action(char* value, WebUI::AuthenticationLevel auth_level, WebUI::ESPResponseStream* out) {
    
    if (_cmdChecker && _cmdChecker()) {
        return Error::AnotherInterfaceBusy;
    }
    char empty = '\0';
    if (!value) {
        value = &empty;
    }
    WebUI::espresponse = out;
    return _action(value, auth_level);
};

namespace WebUI {
    static int webColumn = 0;
    // We create a variety of print functions to make the rest
    // of the code more compact and readable.
    static void webPrint(const char* s) {
        if (espresponse) {
            espresponse->print(s);
            webColumn += strlen(s);
        }
    }
    static void webPrintSetColumn(int column) {
        while (webColumn < column) {
            webPrint(" ");
        }
    }
    static void webPrint(String s) { webPrint(s.c_str()); }
    static void webPrint(const char* s1, const char* s2) {
        webPrint(s1);
        webPrint(s2);
    }
    static void webPrint(const char* s1, String s2) {
        webPrint(s1);
        webPrint(s2.c_str());
    }
    static void webPrint(const char* s1, const char* s2, const char* s3) {
        webPrint(s1);
        webPrint(s2);
        webPrint(s3);
    }
    static void webPrintln(const char* s) {
        webPrint(s);
        webPrint("\r\n");
        webColumn = 0;
    }
    static void webPrintln(String s) { webPrintln(s.c_str()); }
    static void webPrintln(const char* s1, const char* s2) {
        webPrint(s1);
        webPrintln(s2);
    }
    static void webPrintln(const char* s, String s2) { webPrintln(s, s2.c_str()); }

    static Error showFwInfo(char* parameter, AuthenticationLevel auth_level) {  // ESP800
        webPrint("FW version:");
        webPrint(GRBL_VERSION);
        webPrint(" (");
        webPrint(GRBL_VERSION_BUILD);
        webPrint(")"
                 " # FW target:grbl-embedded  # FW HW:");
#ifdef ENABLE_SD_CARD
        webPrint("Direct SD");
#else
        webPrint("No SD");
#endif
        webPrint("  # primary sd:/sd # secondary sd:none # authentication:");
#ifdef ENABLE_AUTHENTICATION
        webPrint("yes");
#else
        webPrint("no");
#endif
        //to save time in decoding `?`
        webPrintln(" # axis:", String(number_axis->get()));
        return Error::Ok;
    }

#ifdef ENABLE_AUTHENTICATION
    static Error setUserPassword(char* parameter, AuthenticationLevel auth_level) {  // ESP555
        if (*parameter == '\0') {
            user_password->setDefault();
            return Error::Ok;
        }
        if (user_password->setStringValue(parameter) != Error::Ok) {
            webPrintln("Invalid Password");
            return Error::InvalidValue;
        }
        return Error::Ok;
    }
#endif

    static Error setSystemMode(char* parameter, AuthenticationLevel auth_level) {  // ESP444
        parameter = trim(parameter);
        if (strcasecmp(parameter, "RESTART") != 0) {
            webPrintln("Incorrect command");
            return Error::InvalidValue;
        }
        grbl_send(CLIENT_ALL, "[MSG:Restart ongoing]\r\n");
        COMMANDS::restart_ESP();
        return Error::Ok;
    }

    static Error showSysStats(char* parameter, AuthenticationLevel auth_level) {  // ESP420
        webPrintln("Chip ID: ", String((uint16_t)(ESP.getEfuseMac() >> 32)));
        webPrintln("CPU Frequency: ", String(ESP.getCpuFreqMHz()) + "Mhz");
        webPrintln("CPU Temperature: ", String(temperatureRead(), 1) + "C");
        webPrintln("Free memory: ", ESPResponseStream::formatBytes(ESP.getFreeHeap()));
        webPrintln("SDK: ", ESP.getSdkVersion());
        webPrintln("Board Version: ", "DLC32 V003"); // mks fix
        webPrintln("Firmware: ", "DLC32 V1.10C"); // mks fix
        webPrintln("Flash Size: ", ESPResponseStream::formatBytes(ESP.getFlashChipSize()));

        // Round baudRate to nearest 100 because ESP32 can say e.g. 115201
        webPrintln("Baud rate: ", String((Serial.baudRate() / 100) * 100));

        webPrint("FW version: ");
        webPrint(GRBL_VERSION);
        webPrint(" (");
        webPrint(GRBL_VERSION_BUILD);
        webPrint(") (ESP32)");
        webPrintln("");
        return Error::Ok;
    }

#ifdef ENABLE_SD_CARD
    static Error openSDFile(char* parameter) {
        if (*parameter == '\0') {
            webPrintln("Missing file name!");
            return Error::InvalidValue;
        }
        String path = trim(parameter);
        if (path[0] != '/') {
            path = "/" + path;
        }
        SDState state = get_sd_state(true);
        if (state != SDState::Idle) {
            if (state == SDState::NotPresent) {
                webPrintln("No SD Card");
                return Error::FsFailedMount;
            } else {
                webPrintln("SD Card Busy");
                return Error::FsFailedBusy;
            }
        }
        if (!openFile(SD, path.c_str())) {
            report_status_message(Error::FsFailedRead, (espresponse) ? espresponse->client() : CLIENT_ALL);
            webPrintln("");
            return Error::FsFailedOpenFile;
        }
        return Error::Ok;
    }





static Error sendSDList(char* parameter, AuthenticationLevel auth_level){
    ext_listFile(SD, "/", CLIENT_SERIAL);

    return Error::Ok;
}

static Error sendSDpreview(char* parameter, AuthenticationLevel auth_level){
    ext_sendPreview(SD, parameter, CLIENT_SERIAL);

    return Error::Ok;
}

static Error sendSDfile(char* parameter, AuthenticationLevel auth_level){
    return ext_sendFile(SD, parameter, CLIENT_SERIAL);
}

    static Error showSDFile(char* parameter, AuthenticationLevel auth_level) {  // ESP221
        if (sys.state != State::Idle && sys.state != State::Alarm) {
            return Error::IdleError;
        }
        Error err;
        if ((err = openSDFile(parameter)) != Error::Ok) {
            return err;
        }
        SD_client = (espresponse) ? espresponse->client() : CLIENT_ALL;
        char fileLine[255];
        while (readFileLine(fileLine, 255)) {
            webPrintln(fileLine);
        }
        webPrintln("");
        closeFile();
        return Error::Ok;
    }

    static Error runSDFile(char* parameter, AuthenticationLevel auth_level) {  // ESP220
        Error err;
        if (sys.state == State::Alarm) {
            webPrintln("Alarm");
            return Error::IdleError;
        }
        if (sys.state != State::Idle) {
            webPrintln("Busy");
            return Error::IdleError;
        }
        if ((err = openSDFile(parameter)) != Error::Ok) {
            return err;
        }
        char fileLine[255];
        if (!readFileLine(fileLine, 255)) {
            //No need notification here it is just a macro
            closeFile();
            webPrintln("");
            return Error::Ok;
        }
        SD_client     = (espresponse) ? espresponse->client() : CLIENT_ALL;
        SD_auth_level = auth_level;
        // execute the first line now; Protocol.cpp handles later ones when SD_ready_next
        report_status_message(execute_line(fileLine, SD_client, SD_auth_level), SD_client);
        report_realtime_status(SD_client);
        webPrintln("");
        return Error::Ok;
    }

    static Error deleteSDObject(char* parameter, AuthenticationLevel auth_level) {  // ESP215
        parameter = trim(parameter);
        if (*parameter == '\0') {
            webPrintln("Missing file name!");
            return Error::InvalidValue;
        }
        SDState state = get_sd_state(true);
        if (state != SDState::Idle) {
            webPrintln((state == SDState::NotPresent) ? "No SD card" : "Busy");
            return Error::Ok;
        }
        String path = parameter;
        if (parameter[0] != '/') {
            path = "/" + path;
        }
        File file2del = SD.open(path);
        if (!file2del) {
            webPrintln("Cannot stat file!");
            return Error::FsFileNotFound;
        }
        if (file2del.isDirectory()) {
            if (!SD.rmdir(path)) {
                webPrintln("Cannot delete directory! Is directory empty?");
                return Error::FsFailedDelDir;
            }
            webPrintln("Directory deleted.");
        } else {
            if (!SD.remove(path)) {
                webPrintln("Cannot delete file!");
                return Error::FsFailedDelFile;
            }
            webPrintln("File deleted.");
        }
        file2del.close();
        return Error::Ok;
    }

    static Error listSDFiles(char* parameter, AuthenticationLevel auth_level) {  // ESP210
        SDState state = get_sd_state(true);

        if (state != SDState::Idle) {
            if (state == SDState::NotPresent) {
                webPrintln("No SD Card");
                return Error::FsFailedMount;
            } else {
                webPrintln("SD Card Busy");
                return Error::FsFailedBusy;
            }
        }
        
        webPrintln("");
        listDir(SD, "/", 10, espresponse->client());
        String ssd = "[SD Free:" + ESPResponseStream::formatBytes(SD.totalBytes() - SD.usedBytes());
        ssd += " Used:" + ESPResponseStream::formatBytes(SD.usedBytes());
        ssd += " Total:" + ESPResponseStream::formatBytes(SD.totalBytes());
        ssd += "]";
        webPrintln(ssd);
        SD.end();
        return Error::Ok;
    }
#endif

    static Error showSDStatus(char* parameter, AuthenticationLevel auth_level) {  // ESP200
        const char* resp = "No SD card";
#ifdef ENABLE_SD_CARD
        switch (get_sd_state(true)) {
            case SDState::Idle:
                resp = "SD card detected";
                break;
            case SDState::NotPresent:
                resp = "No SD card";
                break;
            default:
                resp = "Busy";
        }
#else
        resp = "SD card not enabled";
#endif
        webPrintln(resp);
        return Error::Ok;
    }

    static Error showWebHelp(char* parameter, AuthenticationLevel auth_level) {  // ESP0
        webPrintln("Persistent web settings - $name to show, $name=value to set");
        webPrintln("ESPname FullName         Description");
        webPrintln("------- --------         -----------");
        for (Setting* s = Setting::List; s; s = s->next()) {
            if (s->getType() == WEBSET) {
                if (s->getGrblName()) {
                    webPrint(" ", s->getGrblName());
                }
                webPrintSetColumn(8);
                webPrint(s->getName());
                webPrintSetColumn(25);
                webPrintln(s->getDescription());
            }
        }
        webPrintln("");
        webPrintln("Other web commands: $name to show, $name=value to set");
        webPrintln("ESPname FullName         Values");
        webPrintln("------- --------         ------");
        for (Command* cp = Command::List; cp; cp = cp->next()) {
            if (cp->getType() == WEBCMD) {
                if (cp->getGrblName()) {
                    webPrint(" ", cp->getGrblName());
                }
                webPrintSetColumn(8);
                webPrint(cp->getName());
                if (cp->getDescription()) {
                    webPrintSetColumn(25);
                    webPrintln(cp->getDescription());
                } else {
                    webPrintln("");
                }
            }
        }
        return Error::Ok;
    }

    // WEB_COMMON should always be defined.  It is a trick to make the definitions
    // line up while allowing VSCode code folding to work correction.
#define WEB_COMMON

    void make_web_settings() {
        // If authentication enabled, display_settings skips or displays <Authentication Required>
        // RU - need user or admin password to read
        // WU - need user or admin password to set
        // WA - need admin password to set
#ifdef WEB_COMMON
        new WebCommand(NULL, WEBCMD, WG, "ESP800", "Firmware/Info", showFwInfo, anyState);
#endif
#ifdef ENABLE_AUTHENTICATION
        new WebCommand("password", WEBCMD, WA, "ESP555", "WebUI/SetUserPassword", setUserPassword);
#endif
#ifdef WEB_COMMON
        new WebCommand("RESTART", WEBCMD, WA, "ESP444", "System/Control", setSystemMode);
        new WebCommand(NULL, WEBCMD, WU, "ESP420", "System/Stats", showSysStats, anyState);
#endif
#ifdef ENABLE_SD_CARD
        new WebCommand("path", WEBCMD, WU, "ESP221", "SD/Show", showSDFile);
        new WebCommand("path", WEBCMD, WU, "ESP220", "SD/Run", runSDFile);
        new WebCommand("file_or_directory_path", WEBCMD, WU, "ESP215", "SD/Delete", deleteSDObject);
        new WebCommand(NULL, WEBCMD, WU, "ESP210", "SD/List", listSDFiles);
        
        new WebCommand("path", WEBCMD, WU, "SDL", "SDList", sendSDList);
        new WebCommand("path", WEBCMD, WU, "SDP", "SDPreview", sendSDpreview);
        new WebCommand("path", WEBCMD, WU, "SDF", "SDPreview", sendSDfile);


#endif
#ifdef WEB_COMMON
        new WebCommand(NULL, WEBCMD, WU, "ESP200", "SD/Status", showSDStatus);
#endif
#ifdef WEB_COMMON
        new WebCommand(NULL, WEBCMD, WG, "ESP0", "WebUI/Help", showWebHelp, anyState);
        new WebCommand(NULL, WEBCMD, WG, "ESP", "WebUI/Help", showWebHelp, anyState);
#endif
        // WebUI Settings
        // Standard WEBUI authentication is user+ to get, admin to set unless otherwise specified
#ifdef ENABLE_AUTHENTICATION
        user_password  = new StringSetting("User password",
                                          WEBSET,
                                          WA,
                                          NULL,
                                          "WebUI/UserPassword",
                                          DEFAULT_USER_PWD,
                                          MIN_LOCAL_PASSWORD_LENGTH,
                                          MAX_LOCAL_PASSWORD_LENGTH,
                                          &COMMANDS::isLocalPasswordValid);
        admin_password = new StringSetting("Admin password",
                                           WEBSET,
                                           WA,
                                           NULL,
                                           "WebUI/AdminPassword",
                                           DEFAULT_ADMIN_PWD,
                                           MIN_LOCAL_PASSWORD_LENGTH,
                                           MAX_LOCAL_PASSWORD_LENGTH,
                                           &COMMANDS::isLocalPasswordValid);
#endif
    }
}
