/*
  SDCard.cpp - Adds SD Card Features to Grbl_ESP32
  Part of Grbl_ESP32

  Copyright (c) 2018 Barton Dring Buildlog.net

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

#include "Config.h"
#include "mks/MKS_LVGL.h"
#ifdef ENABLE_SD_CARD
#    include "SDCard.h"

File                       myFile;
bool                       SD_ready_next = false;  // Grbl has processed a line and is waiting for another
uint8_t                    SD_client     = CLIENT_SERIAL;
// uint8_t                    SD_client     = CLIENT_SD;
WebUI::AuthenticationLevel SD_auth_level = WebUI::AuthenticationLevel::LEVEL_GUEST;
uint32_t                   sd_current_line_number;     // stores the most recent line number read from the SD
static char                comment[LINE_BUFFER_SIZE];  // Line to be executed. Zero-terminated.

#define USE_HSPI_FOR_SD 1
#ifdef USE_HSPI_FOR_SD
SPIClass SPI_H(HSPI);
#define SD_SPI SPI_H
#else
#define SD_SPI SPI
#endif

// attempt to mount the SD card
/*bool sd_mount()
{
  if(!SD.begin()) {
    report_status_message(Error::FsFailedMount, CLIENT_SERIAL);
    return false;
  }
  return true;
}*/

bool filename_check(char *str, uint16_t num) {

    char *p, *j, *k;
    
    if(num > 128) return false;
    // if(((str[num-1]=='c')||(str[num-1]='C')) && ((str[num-2] == 'n')||(str[num-2] == 'N'))) return true;  // .nc

    p = strstr(str, ".nc");
    if(p == NULL) p = strstr(str, ".NC");
    else return true;
        
    j = strstr(str, ".gcode");
    if(j == NULL) j = strstr(str, ".GCODE");
    else return true;

    k = strstr(str, ".gc");
    if(k == NULL) k = strstr(str, ".GC");
    else return true;

    if((p!=NULL) || (j!=NULL) || (k!=NULL)) return true;
    else return false;
}

char filename_check_str[255];
void listDir(fs::FS& fs, const char* dir, uint8_t levels, uint8_t client) {
    //char temp_filename[128]; // to help filter by extension	TODO: 128 needs a definition based on something

    File root = fs.open(dir);
    grbl_sendf(CLIENT_SERIAL,"SD list dir\n");
    if (!root) {
        report_status_message(Error::FsFailedOpenDir, client);
        return;
    }
    if (!root.isDirectory()) {
        report_status_message(Error::FsDirNotFound, client);
        return;
    }
    File file = root.openNextFile();
    while (file) {
        if (file.isDirectory()) {
            if (levels) {
                listDir(fs, file.name(), levels - 1, client);
            }
        } else {
            memset(filename_check_str, 0, sizeof(filename_check_str));
            strcpy(filename_check_str, file.name());
            if(filename_check(filename_check_str, strlen(filename_check_str)) == true) {
                grbl_sendf(CLIENT_ALL, "[FILE:%s|SIZE:%d]\r\n", file.name(), file.size());
                // grbl_send(CLIENT_ALL, "check\n");
            }
        }
        file = root.openNextFile();
    }
}


void ext_SDCard_Ok(fs::FS& fs, uint8_t client) {

    if (get_sd_state(true) == SDState::Idle) {
        grbl_sendf(client, "/SD\n");
    }else{
        grbl_sendf(client, "/NA\n");
    }
}

void ext_listFile(fs::FS& fs, const char* name, uint8_t client) {

    ext_SDCard_Ok(fs, client);

    File root = fs.open(name);
    if (!root) {
        report_status_message(Error::FsFailedOpenDir, client);
        return;
    }
    if (!root.isDirectory()) {
        report_status_message(Error::FsDirNotFound, client);
        return;
    }
    grbl_sendf(client,"/>list\n");
    File file = root.openNextFile();
    while (file) {     
        if (file.isDirectory()) {
            
        }else{
            
            if (strncmp(file.name(), "/.", 2) != 0)
            {
                grbl_sendf(client, "/[%s]\n", file.name() + 1);
            }    
        }
        file = root.openNextFile();
    }
    file.close();
    grbl_sendf(client, "/<list\n");
}



void ext_sendPreview(fs::FS& fs, const char* name, uint8_t client) {

    ext_SDCard_Ok(fs, client);

    File file = fs.open(name);
    if (!file) {
        report_status_message(Error::FsFailedOpenFile, client);
        return;
    }

    grbl_sendf(client,"/>preview\n");
    uint16_t c = 0;
    String line_str;
    char line[50];
    char chr;
    uint8_t n = 0;

    while(file.available()){    
    chr = file.read();
        if(n >= 14){break;}
        if(chr != 10 && c < 50)
        {
            line_str += char(chr);
            c ++;
        }else{
            line_str.toCharArray(line, 50);
            line_str = "";
            c = 0;
            n ++;
            grbl_sendf(client, "/(%s)\n", line);
        }
        
    }
    file.close();   
    grbl_sendf(client,"/<preview\n");
}


// Sends one block of a file to the panel. Parameter: "<byte offset>,<block size>,<name>". The panel requests block after block and
// repeats a block if a line got lost. Comments, empty lines, leading and trailing spaces, non-printable characters and "|" are
// removed, spaces inside a line are kept. Several lines are packed into one, so the line end and CRC are sent less often.
//   />b<offset>                                        begin
//   /{<text>|<text>|...}                               lines, each at most EXT_LINE_MAX characters, at most EXT_PACK_MAX in all
//   /!<n>                                              n-th line of this block is too long, transfer canceled
//   /<b<offset>,<next offset>,<lines>,<n>,<size>       end: number of sent lines, number of lines in the file part
static const uint8_t  EXT_LINE_MAX   = 49;     // MAX_PROG_LINE - 1 of the panel
static const uint8_t  EXT_PACK_MAX   = 220;    // with "/{", "}", CRC and line end it must fit into the line buffer of the panel (256)
static const uint16_t EXT_BLOCK_SIZE = 1400;   // must fit into the receive buffer of the panel (2048)
static const uint16_t EXT_READ_SIZE  = 32000;  // limits the time for long comments

// Sends the packed lines, returns the number of sent characters
static uint16_t ext_sendPack(uint8_t client, char* pack, uint8_t length) {
    char out[EXT_PACK_MAX + 8];
    pack[length] = '\0';
    snprintf(out, sizeof(out), "/{%s}\n", pack);
    grbl_send(client, out);
    return length + 9;  // with CRC
}

Error ext_sendFile(fs::FS& fs, char* parameter, uint8_t client) {
    char* name = parameter ? strchr(parameter, ',') : NULL;
    if (name == NULL) {
        return Error::InvalidValue;
    }
    uint32_t offset = strtoul(parameter, NULL, 10);
    uint32_t limit  = strtoul(name + 1, NULL, 10);  // the panel asks for smaller blocks if the line is disturbed
    name            = strchr(name + 1, ',');
    if (name == NULL) {
        return Error::InvalidValue;
    }
    name++;
    if (limit > EXT_BLOCK_SIZE) {
        limit = EXT_BLOCK_SIZE;
    }

    if (sys.state != State::Idle && sys.state != State::Alarm) {
        return Error::IdleError;
    }
    if (get_sd_state(offset == 0) != SDState::Idle) {
        return Error::FsFailedMount;
    }
    File file = fs.open(name);
    if (!file) {
        return Error::FsFailedOpenFile;
    }
    uint32_t size = file.size();
    if (offset > size || !file.seek(offset)) {
        file.close();
        return Error::FsFailedRead;
    }

    char     out[80];
    char     line[EXT_LINE_MAX + 1];
    char     pack[EXT_PACK_MAX + 1];
    uint8_t  packed    = 0;  // characters in pack
    uint8_t  length    = 0;
    uint8_t  comment   = 0;  // 1 = in "(...)", 2 = after ";"
    uint16_t lines     = 0;  // sent lines
    uint16_t raw_lines = 0;  // lines in the file
    uint16_t sent      = 0;
    uint32_t pos       = offset;

    snprintf(out, sizeof(out), "/>b%u\n", offset);
    grbl_send(client, out);

    while (pos < size) {
        int value = file.read();
        if (value < 0) {
            file.close();
            return Error::FsFailedRead;
        }
        pos++;
        char chr = value;

        if (chr != '\n') {
            if (comment == 1 && chr == ')') {
                comment = 0;
            } else if (comment == 0 && chr == '(') {
                comment = 1;
            } else if (comment == 0 && chr == ';') {
                comment = 2;
            } else if (comment == 0 && chr >= 0x20 && chr <= 0x7E && chr != ')' && chr != '|' && !(chr == ' ' && length == 0)) {
                if (length < EXT_LINE_MAX) {
                    line[length++] = chr;
                } else if (chr != ' ') {
                    file.close();
                    snprintf(out, sizeof(out), "/!%u\n", raw_lines + 1);
                    grbl_send(client, out);
                    return Error::Ok;
                }
            }
        }

        if (chr == '\n' || pos == size) {  // the last line may have no line end
            while (length > 0 && line[length - 1] == ' ') {
                length--;
            }
            line[length] = '\0';
            raw_lines++;
            if (length > 0) {
                if (packed > 0 && packed + 1 + length > EXT_PACK_MAX) {
                    sent += ext_sendPack(client, pack, packed);
                    packed = 0;
                }
                if (packed > 0) {
                    pack[packed++] = '|';
                }
                memcpy(pack + packed, line, length);
                packed += length;
                lines++;
            }
            length  = 0;
            comment = 0;
            if (sent + packed + 9 >= limit || pos - offset >= EXT_READ_SIZE) {
                break;
            }
        }
    }
    if (packed > 0) {
        sent += ext_sendPack(client, pack, packed);
    }
    file.close();
    snprintf(out, sizeof(out), "/<b%u,%u,%u,%u,%u\n", offset, pos, lines, raw_lines, size);
    grbl_send(client, out);
    return Error::Ok;
}



char mks_filename_check_str[255];
void mks_listDir(fs::FS& fs, const char* dirname, uint8_t levels) { 

    File root = fs.open(dirname);    //建立文件根目录并打开文件系统

    // root 为空时判断为文件系统打开失败
    if(!root) {
        //...提示文件系统打开失败
        return;
    }

    if (!root.isDirectory()) {
        // ...找不到文件夹（根文件夹）
        return;
    }
    File file = root.openNextFile(); 
    
    while(file) {

        if (file.isDirectory()) {
            if (levels) {
                mks_listDir(fs, file.name(), levels - 1);
            }
        } else {

            memcpy(mks_filename_check_str, file.name(), 255);
            strcpy(mks_filename_check_str, file.name());

            if(filename_check(mks_filename_check_str, strlen(mks_filename_check_str)) == true) {
                if((mks_file_list.file_count >= ((mks_file_list.file_page * MKS_FILE_NUM)-(MKS_FILE_NUM))) 
                    && (mks_file_list.file_count < (mks_file_list.file_page * MKS_FILE_NUM))) {
                    memset(mks_file_list.filename_str[mks_file_list.file_begin_num], 0, sizeof(mks_file_list.filename_str[mks_file_list.file_begin_num]));
                    strcpy(mks_file_list.filename_str[mks_file_list.file_begin_num], mks_filename_check_str);
                    mks_file_list.file_size[mks_file_list.file_begin_num] = file.size();
                    draw_filexx(mks_file_list.file_begin_num, mks_file_list.filename_str[mks_file_list.file_begin_num]);
                    mks_file_list.file_begin_num++;
                }
                mks_file_list.file_count++;
                if(mks_file_list.file_count >= (mks_file_list.file_page * MKS_FILE_NUM)) return;
            }
        }
        file =  root.openNextFile();
    }
}

boolean openFile(fs::FS& fs, const char* path) {
    myFile = fs.open(path);
    if (!myFile) {
        return false;
    }
    set_sd_state(SDState::BusyPrinting);
    SD_ready_next          = false;  // this will get set to true when Grbl issues "ok" message
    sd_current_line_number = 0;
    return true;
}

boolean closeFile() {
    if (!myFile) {
        return false;
    }
    set_sd_state(SDState::Idle);
    SD_ready_next          = false;
    sd_current_line_number = 0;
    myFile.close();
    SD.end();
    return true;
}

boolean setFilePos(uint32_t pos) {
    if (!myFile) {
        return false;
    }

    sd_current_line_number = 0;
    myFile.seek(pos);
}


boolean mks_openFile(fs::FS& fs, const char* path) {
    myFile = fs.open(path);
    if (!myFile) {
        return false;
    }
    return true;
}

/*
  read a line from the SD card
  strip whitespace
  strip comments per http://linuxcnc.org/docs/ja/html/gcode/overview.html#gcode:comments
  make uppercase
  return true if a line is
*/
boolean readFileLine(char* line, int maxlen) {
    if (!myFile) {
        report_status_message(Error::FsFailedRead, SD_client);
        return false;
    }
    sd_current_line_number += 1;
    int len = 0;
    while (myFile.available()) {
        if (len >= maxlen) {
            return false;
        }
        char c = myFile.read();
        if (c == '\n') {
            break;
        }
        line[len++] = c;
    }
    line[len] = '\0';
    return len || myFile.available();
}

boolean readFileBuff(uint8_t *buf, uint32_t size) {

    if(!myFile) {
        report_status_message(Error::FsFailedRead, SD_client);
        return false;
    }
    myFile.read((uint8_t *)buf, size-1);
    return true;
}



// return a percentage complete 50.5 = 50.5%
float sd_report_perc_complete() {
    if (!myFile) {
        return 0.0;
    }
    return (float)myFile.position() / (float)myFile.size() * 100.0f;
}

// mks fix
uint32_t sd_get_current_line_number() {
    return sd_current_line_number;
}

void sd_set_current_line_number(uint32_t num) { 
    sd_current_line_number = num;
}

SDState sd_state = SDState::Idle;

SDState get_sd_state(bool refresh) {
    if (SDCARD_DET_PIN != UNDEFINED_PIN) {
        if (digitalRead(SDCARD_DET_PIN) != SDCARD_DET_VAL) {
            sd_state = SDState::NotPresent;
            return sd_state;
            //no need to go further if SD detect is not correct
        }
    }

    //if busy doing something return state
    if (!((sd_state == SDState::NotPresent) || (sd_state == SDState::Idle))) {
        return sd_state;
    }
    if (!refresh) {
        return sd_state;  //to avoid refresh=true + busy to reset SD and waste time
    }

    //SD is idle or not detected, let see if still the case
    SD.end();
    sd_state = SDState::NotPresent;
    //using default value for speed ? should be parameter
    //refresh content if card was removed
    if (SD.begin((GRBL_SPI_SS == -1) ? SS : GRBL_SPI_SS, SD_SPI, GRBL_SPI_FREQ, "/sd", 2)) {
        if (SD.cardSize() > 0) {
            sd_state = SDState::Idle;
        }
    }
    return sd_state;
}

SDState set_sd_state(SDState state) {
    sd_state = state;
    return sd_state;
}

SDState write_file(const char* path, const char* message) {
    

}

// void SdCard::writeFile(const char* path, const char* message)
// {
// 	// Serial.printf("Writing file: %s\n", path);

// 	File file = SD.open(path, FILE_WRITE);

// 	if (!file)
// 	{
// 		Serial.println("Failed to open file for writing");
// 		return;
// 	}
// 	if (file.print(message))
// 	{
// 		// Serial.println("File written");
// 	}
// 	else
// 	{
// 		Serial.println("Write failed");
// 	}
// 	file.close();
// }

void sd_get_current_filename(char* name) {
    if (myFile) {
        strcpy(name, myFile.name());
    } else {
        name[0] = 0;
    }
}

bool sd_file_check(const char* path) {

    if(!myFile)  return false;

    if(!(SD.open(path))) return false;
    else return true;
}


#endif  //ENABLE_SD_CARD
