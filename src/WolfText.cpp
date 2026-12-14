#include "WolfText.h"
#include "j2me_host.h"

#include <algorithm>
#include <stdexcept>

namespace oeedit {
namespace {
using Bytes=std::vector<uint8_t>;
constexpr size_t GroupsPerLanguage=17,FirstLevelGroup=6,MaxGroupBytes=32767,MaxBankBytes=16*1024*1024;
constexpr unsigned BankEnd=255;

struct Row {
    size_t indexOffset,begin,end;
    unsigned bank;
};
struct Directory {
    Bytes index;
    std::vector<Row> rows;
    std::map<unsigned,size_t> terminators;
};
std::string BankName(unsigned bank) { return "strings"+std::to_string(bank)+".bin"; }
Bytes ReadEntry(const std::string& name,size_t limit) {
    Bytes bytes;
    if (!J2meReadRawEntry(name.c_str(),bytes,limit))
        throw std::runtime_error("Cannot read Wolf RPG text entry "+name+".");
    return bytes;
}
size_t ReadOffset(const Bytes& data,size_t at) {
    return size_t(data[at])|(size_t(data[at+1])<<8)|(size_t(data[at+2])<<16)|(size_t(data[at+3])<<24);
}
void WriteOffset(Bytes& data,size_t at,size_t value) {
    for (unsigned i=0;i<4;++i) data[at+i]=uint8_t(value>>(i*8));
}
Directory ReadDirectory() {
    Directory result;
    result.index=ReadEntry("strings.idx",8192);
    const auto& index=result.index;
    const auto error=[] { return std::runtime_error("Invalid Wolf RPG string directory."); };
    if (index.size()<12 || (index.size()-2)%5) throw error();
    const auto count=size_t(index[0])|(size_t(index[1])<<8);
    unsigned active=BankEnd;
    for (size_t at=2;at<index.size();at+=5) {
        const unsigned bank=index[at];
        const auto first=ReadOffset(index,at+1);
        if (bank==BankEnd) {
            if (active==BankEnd || !result.terminators.emplace(active,at+1).second) throw error();
            active=BankEnd;
            continue;
        }
        if (active==BankEnd) active=bank;
        if (active!=bank || at+5>=index.size() || (index[at+5]!=bank && index[at+5]!=BankEnd)) throw error();
        const auto last=ReadOffset(index,at+6);
        if (last<first || last>MaxBankBytes || last-first>MaxGroupBytes) throw error();
        result.rows.push_back({at+1,first,last,bank});
    }
    if (active!=BankEnd || result.rows.size()!=count || !count || count%GroupsPerLanguage) throw error();
    return result;
}
size_t RowFor(const Directory& directory,int slot,size_t language) {
    if (slot<1 || slot>10 || language>=directory.rows.size()/GroupsPerLanguage)
        throw std::runtime_error("Invalid Wolf RPG level or language.");
    return GroupsPerLanguage*language+FirstLevelGroup+size_t(slot-1);
}
Bytes ReadBank(const Directory& directory,unsigned bank) {
    auto content=ReadEntry(BankName(bank),MaxBankBytes);
    if (content.size()!=ReadOffset(directory.index,directory.terminators.at(bank)))
        throw std::runtime_error("Wolf RPG text bank length differs from its index.");
    return content;
}
std::vector<std::string> Decode(const Row& row,const Bytes& content) {
    std::vector<std::string> strings;
    auto first=content.begin()+row.begin;
    const auto end=content.begin()+row.end;
    while (first<end) {
        const auto zero=std::find(first,end,uint8_t(0));
        if (zero==end) throw std::runtime_error("Unterminated Wolf RPG text entry.");
        strings.emplace_back(first,zero);
        first=zero+1;
    }
    return strings;
}
}

std::size_t WolfLanguageCount() { return ReadDirectory().rows.size()/GroupsPerLanguage; }

std::vector<std::string> ReadWolfMapStrings(int slot,size_t language) {
    const auto directory=ReadDirectory();
    const auto& row=directory.rows[RowFor(directory,slot,language)];
    return Decode(row,ReadBank(directory,row.bank));
}

std::map<std::string,Bytes> EncodeWolfMapStrings(int slot,const WolfStringEdits& edits) {
    auto directory=ReadDirectory();
    std::map<unsigned,std::map<size_t,Bytes>> changes;
    std::map<unsigned,Bytes> stock;
    for (const auto& [language,strings]:edits) {
        const auto index=RowFor(directory,slot,language);
        const auto& row=directory.rows[index];
        auto it=stock.find(row.bank);
        if (it==stock.end()) it=stock.emplace(row.bank,ReadBank(directory,row.bank)).first;
        const auto existing=Decode(row,it->second);
        if (strings.size()!=existing.size()) throw std::runtime_error("Keep the original Wolf RPG text indexes.");
        if (strings==existing) continue;
        auto& bytes=changes[row.bank][index];
        for (const auto& str:strings) {
            if (str.find('\0')!=str.npos || str.size()>=MaxGroupBytes-bytes.size())
                throw std::runtime_error("The Wolf RPG text group is too large.");
            bytes.insert(bytes.end(),str.begin(),str.end());
            bytes.push_back(0);
        }
    }
    std::map<std::string,Bytes> replacements;
    for (const auto& [bank,rows]:changes) {
        const auto& old=stock.at(bank);
        Bytes bytes;
        size_t cursor=0;
        for (size_t i=0;i<directory.rows.size();++i) {
            const auto& row=directory.rows[i];
            if (row.bank!=bank) continue;
            bytes.insert(bytes.end(),old.begin()+cursor,old.begin()+row.begin);
            WriteOffset(directory.index,row.indexOffset,bytes.size());
            const auto replacement=rows.find(i);
            if (replacement==rows.end()) bytes.insert(bytes.end(),old.begin()+row.begin,old.begin()+row.end);
            else bytes.insert(bytes.end(),replacement->second.begin(),replacement->second.end());
            cursor=row.end;
        }
        if (bytes.size()>MaxBankBytes) throw std::runtime_error("The Wolf RPG text bank is too large.");
        WriteOffset(directory.index,directory.terminators.at(bank),bytes.size());
        replacements.emplace(BankName(bank),std::move(bytes));
    }
    if (!replacements.empty()) replacements.emplace("strings.idx",std::move(directory.index));
    return replacements;
}
}
