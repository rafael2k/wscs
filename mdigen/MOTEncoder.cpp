/******************************************************************************\
 * British Broadcasting Corporation
 * Copyright (c) 2006
 *
 * Author(s):  Julian Cable, Ollie Haffenden, Andrew Murphy
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/

#include <iostream>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <dirent.h>
#include <syslog.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <string.h>

#include <zlib.h>

#include <timestamp.h>
#include <packetencoder.h>
#include <platform.h>
#include "MOTEncoder.h"

using namespace std;

MOTEncoder::MOTEncoder(): packet_queue(), in_dir(),
    block_size(0), packet_encoder(), directory(),  dge(), current_object(),
    flags(), in_file(-1),max_queue_depth(100), segment(0), dir_interval(120.0e3),
    known_files(), last_scan(0.0), scan_interval(2.0e3)
{
}

MOTEncoder::MOTEncoder(const MOTEncoder& o): packet_queue(), in_dir(o.in_dir),
    block_size(o.block_size), packet_encoder(), directory(),  dge(), current_object(),
    flags(o.flags), in_file(-1), max_queue_depth(100), segment(0), dir_interval(30.0e3),
    known_files(), last_scan(0.0), scan_interval(2.0e3)
{
}

MOTEncoder& MOTEncoder::operator=(const MOTEncoder& o)
{
    in_dir = o.in_dir;
    block_size = o.block_size;
    flags = o.flags;
    in_file = -1;
    return *this;
}

MOTEncoder::~MOTEncoder()
{
    if(in_file>=0)
    {
        close(in_file);
    }
}

/* MOTEncoder state:
x  string in_dir, out_dir;
?x  uint16_t next_transport_id;
x  bool use_crc, use_compression, use_directory;
x  uint16_t block_size;
  PacketEncoder packet_encoder;
x  MotDirectory directory;
  DataGroupEncoder dge;
x  map<string, MotObject>::iterator current_object;
*/

void MOTEncoder::ReConfigure(
    const string& encoder_id_param,
    const string & in,
    uint16_t block_sizep, uint16_t packet_id,
    uint16_t packet_size,
    Flags& flagsp,
    vector<string>& compressible,
    map<uint8_t,string>& profile_index
)
{
    known_files.clear();
    last_scan = 0.0;
    encoder_id = encoder_id_param;
    in_dir = in;
    block_size = block_sizep;
    packet_encoder.packet_id = packet_id;
    packet_encoder.packet_size = packet_size;
    flags = flagsp;
    directory.clear();
    directory.setSortedHeaderInformation();
    directory.setAlwaysSendMimeType(flags.always_send_mime_type);
    //directory.next_transport_id = 0; // should this be continuous across reconfigurations?
    for (map<uint8_t,string>::iterator i = profile_index.begin();
            i != profile_index.end(); i++)
    {
        directory.setDirectoryIndex(i->first, i->second);
    }
    // work out the DGE overhead
    dge.Configure(flags.crc, true, true);
    {
        bytevector dg;
        bytevector data;
        dge.putDataGroupSegment(dg, 0, data, 4U, 0, 0, true);
        dg_payload_size = block_size - dg.size();
    }
    // clear the output queue
    while(!packet_queue.empty()) packet_queue.pop();
    if(in_file>=0)
    {
        close(in_file);
        in_file = -1;
    }
    current_object = directory.objects.end();
    last_sent_dir = 0.0;
}

void MOTEncoder::next_packet(vector<uint8_t>& out, size_t max, double stoptime)
{
    if(scan_input_directory() && flags.directory_mode)
        code_MOTdirectory();
    if(packet_queue.empty())
        fill(stoptime);
    if(packet_queue.empty())
    {
        //cout << "MOTEncoder: queue empty" << endl;
        return;
    } else {
        //cout << "MOTEncoder: queue OK" << endl;
    }
    if(packet_queue.front().size()<=max) {
        const vector<uint8_t>& p = packet_queue.front();
        out.insert(out.end(), p.begin(), p.end());
        packet_queue.pop();
    } else {
        cerr << "MOTEncoder: packet queue size mismatch with packet mux" << endl;
        cerr.flush();
    }
}

void MOTEncoder::fill(double stoptime)
{
    timespec t;
    clock_getrealtime(&t);
    double now_ms = 1000.0*double(t.tv_sec) + double (t.tv_nsec) / 1.0e6;
    if(flags.directory_mode && (now_ms-last_sent_dir)>dir_interval)
    {
        code_MOTdirectory();  // sending compressed and/or uncompressed?
        last_sent_dir = now_ms;
    }
    while(packet_queue.size() < max_queue_depth && now_ms < stoptime)
    {
        if(in_file<0) {
            segment = 0;
            move_directory_iterator();
            if (current_object == directory.objects.end()) {
                return; // nothing we can do
            }
            MotObject& m = current_object->second;
            string inp = in_dir + "/" + m.file_name;
            in_file = open(inp.c_str(), O_RDONLY);
            if(flags.directory_mode==false) {
                codefileheader(m);
            }
            //cout << "sending " << m.file_name << " as tid " << m.transport_id << endl;
        }
        if (in_file<0) {
            return; // nothing we can do
        }
        get_one_data_unit(current_object->second.transport_id);
        clock_getrealtime(&t);
        now_ms = 1000.0*double(t.tv_sec) + double (t.tv_nsec) / 1.0e6;
    }
}

void MOTEncoder::move_directory_iterator()
{
    if(current_object != directory.objects.end()) {
        current_object++;
    }
    if (current_object == directory.objects.end()) {
        current_object = directory.objects.begin();
    }
}

void MOTEncoder::get_one_data_unit(uint16_t transport_id)
{
    bytevector dg;
    vector<uint8_t> data(dg_payload_size);
    bool last;
    size_t r = read(in_file, (char*)&data[0], dg_payload_size);
    if(r<data.size())
        data.resize(r);
    if(r==0 || r < dg_payload_size) {
        close(in_file);
        in_file = -1;
        last = true;
    } else {
        last = false;
    }
    dge.putDataGroupSegment(dg, transport_id, data, 4U, segment & 0x0f, segment, last);
    packet_encoder.makeDataUnit(packet_queue, dg.data());
    segment++;
    //cout << "put segment, queue length is " << packet_queue.size() << endl;
}

void MOTEncoder::compress(bytevector& out, const bytevector& in)
{
    Bytef* o = new Bytef[2*in.size()];
    z_stream strm;
    strm.zalloc = Z_NULL;
    strm.zfree = Z_NULL;
    strm.opaque = Z_NULL;
    strm.next_in = (Bytef*)&in.data()[0];
    strm.next_out = o;
    strm.avail_in = in.size();
    strm.avail_out = 2*in.size();
    if(deflateInit2(&strm, 9, Z_DEFLATED, 16+15, 8, Z_DEFAULT_STRATEGY)!=Z_OK)
        throw(string("zlib init error"));
    if(deflate(&strm, Z_FINISH)!=Z_STREAM_END)
        throw(string("zlib process error"));
    if(deflateEnd(&strm)!=Z_OK)
        throw(string("zlib finish error"));
    out.putbytes((char*)o, strm.total_out);
    delete[] o;
}

void MOTEncoder::gzip_file(const string& dst, const string & src)
{
    //cout << "gzip open: " << src << " -> " << dst << endl;
    gzFile out = gzopen(dst.c_str(), "wb");
    if (!out) {
        cerr << "gzip File open fail for file descriptor" << dst << endl;
        cerr.flush();
        return;
    }
    ifstream in(src.c_str(), ios::in | ios::binary);
    if (!in.is_open()) {
        gzclose(out);
        cerr << "gzip File open fail for " << src << endl;
        cerr.flush();
        return;
    }
    char buf[255];
    memset(buf, 0, sizeof(buf));
    while (in.good()) {
        in.read(buf, 200);
        gzwrite(out, buf, in.gcount());
    }
    gzclose(out);
    in.close();
    //cout << "gzip closed: " << src << " -> " << dst << endl;
}

void MOTEncoder::code_MOTdirectory()
{
    bytevector dir;
    directory.put_to(dir);
    if(flags.send_uncompressed_dir) {
        bytevector dg;
        dge.putDataGroupSegment(dg, directory.transport_id, dir, 6U, 0, 0, true);
        packet_encoder.makeDataUnit(packet_queue, dg.data());
        //cout << "sending " << dg.size() << " byte directory on packet id " << packet_encoder.packet_id << " tid " << directory.transport_id << endl;
    }

    if(flags.send_compressed_dir) {
        bytevector cdir, dircompressed, dg;
        compress(dircompressed, dir);
        cdir.put(1, 1); // CF compression flag
        cdir.put(0, 1); // rfu
        cdir.put(9+dircompressed.size(), 30); // entity size
        cdir.put(1, 8);
        cdir.put(0, 2); // rfu
        cdir.put(dir.size(), 30); // uncompressed data size
        cdir.put(dircompressed);
        dge.putDataGroupSegment(dg, directory.transport_id, cdir, 7U, 0, 0, true);
        packet_encoder.makeDataUnit(packet_queue, dg.data());
        //cout << "sending " << dg.size() << " byte compressed directory on packet id " << packet_encoder.packet_id << endl;
    }
}

void MOTEncoder::codefileheader(const MotObject & m)
{
    bytevector dg;
    bytevector data;
    m.putHeader(data);
    dge.putDataGroupSegment(dg, m.transport_id, data, 3U, m.object_version, 0, true);
    packet_encoder.makeDataUnit(packet_queue, dg.data());
}

/* The input directory is scanned again every few seconds (the FAM file alteration monitor
   which the BBC code used is gone): new files are added to the carousel, changed ones (size or
   modification time) get a new object version, deleted ones are dropped. Subdirectories are
   scanned too, their files named by their path below the input directory (for a broadcast
   website); names starting with a dot are skipped, so a file can be written under a dot name
   and renamed into place when complete. */
void MOTEncoder::scan_tree(const string& rel, map<string, FileState>& found) const
{
    const string path = rel.empty() ? in_dir : in_dir + "/" + rel;
    DIR* d = opendir(path.c_str());
    if(d == NULL)
        return;
    for(struct dirent* e = readdir(d); e != NULL; e = readdir(d)) {
        if(e->d_name[0] == '.')
            continue;
        const string name = rel.empty() ? string(e->d_name) : rel + "/" + e->d_name;
        struct stat st;
        if(stat((in_dir + "/" + name).c_str(), &st) != 0)
            continue;
        if(S_ISDIR(st.st_mode))
            scan_tree(name, found);
        else if(S_ISREG(st.st_mode) && st.st_size > 0)
            found[name] = FileState(st.st_size, st.st_mtime);
    }
    closedir(d);
}

bool MOTEncoder::scan_input_directory()
{
    timespec t;
    clock_getrealtime(&t);
    const double now_ms = 1000.0*double(t.tv_sec) + double(t.tv_nsec) / 1.0e6;
    if(now_ms - last_scan < scan_interval)
        return false;
    last_scan = now_ms;
    map<string, FileState> found;
    scan_tree("", found);
    bool changed = false;
    // deleted or changed files: stop sending the one in progress
    for(map<string, FileState>::iterator i = known_files.begin(); i != known_files.end(); ) {
        map<string, FileState>::const_iterator f = found.find(i->first);
        const bool gone = (f == found.end());
        const bool modified = !gone && !(f->second == i->second);
        if(gone || modified) {
            if(current_object != directory.objects.end() && current_object->first == i->first) {
                if(in_file >= 0) {
                    close(in_file);
                    in_file = -1;
                }
                current_object = directory.objects.end();
            }
            changed = true;
        }
        if(gone) {
            cout << "MOT " << encoder_id << ": deleted " << i->first << endl;
            directory.delete_file(i->first);
            known_files.erase(i++);
        } else {
            if(modified) {
                /* a new transport id, not only a new version: a receiver which has the
                   object complete ignores more segments with the same id (Dream does) */
                cout << "MOT " << encoder_id << ": changed " << i->first << endl;
                directory.delete_file(i->first);
                directory.add_file(i->first, f->second.size);
                i->second = f->second;
            }
            ++i;
        }
    }
    for(map<string, FileState>::const_iterator f = found.begin(); f != found.end(); ++f) {
        if(known_files.count(f->first) == 0) {
            cout << "MOT " << encoder_id << ": added " << f->first << " (" << f->second.size << " bytes)" << endl;
            directory.add_file(f->first, f->second.size);
            known_files[f->first] = f->second;
            changed = true;
        }
    }
    if(changed)
        current_object = directory.objects.end();
    return changed;
}
