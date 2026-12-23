#pragma once
#include <cstdio>
#include <string>
#include <string_view>
namespace fmt{
using string_view=std::string_view;
template<class T,class C=char>struct formatter{
template<class V,class X>auto format(const V&,X& x)const{return x.out();}
};
template<class... A>std::string format(string_view text,const A&...){return std::string(text);}
template<class... A>void print(string_view text,const A&...){std::fwrite(text.data(),1,text.size(),stderr);}
template<class... A>void print(std::FILE* file,string_view text,const A&...){std::fwrite(text.data(),1,text.size(),file);}
}
