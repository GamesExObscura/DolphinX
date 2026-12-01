#include "async_wait.hpp"
#include <iostream>
#include <thread>

using namespace std::chrono_literals;
using namespace winrt;
using namespace Windows::Foundation;
IAsyncOperation<int> delayed(std::chrono::milliseconds delay) {
    co_await resume_background();
    co_await resume_after(delay);
    co_return 42;
}
IAsyncAction action() { co_await resume_after(80ms); co_return; }
IAsyncOperation<int> failed() { co_await resume_background(); throw hresult_invalid_argument(); co_return 0; }
int main() {
    try {
        init_apartment(apartment_type::multi_threaded);
        for(int i=0;i<4;++i) if(wait_result(delayed(120ms))!=42) throw std::runtime_error("Delayed operation lost its result.");
        wait_result(action());
        bool error=false;try{wait_result(failed());}catch(const hresult_invalid_argument&){error=true;}
        if(!error) throw std::runtime_error("WinRT error was swallowed.");
        auto start=std::chrono::steady_clock::now(); bool timeout=false;
        try{wait_result(delayed(300ms),nullptr,20ms);}catch(const std::runtime_error&){timeout=true;}
        if(!timeout||std::chrono::steady_clock::now()-start>2s) throw std::runtime_error("Async timeout failed.");
        std::atomic_bool stop=false;
        std::jthread cancel([&]{std::this_thread::sleep_for(25ms);stop=true;});
        start=std::chrono::steady_clock::now(); bool stopped=false;
        try{wait_result(delayed(300ms),&stop);}catch(const std::runtime_error&){stopped=true;}
        if(!stopped||std::chrono::steady_clock::now()-start>2s) throw std::runtime_error("Async cancellation failed.");
        // Exercise callback lifetime after a timed-out caller has already left.
        std::this_thread::sleep_for(350ms);
        uninit_apartment();
        std::cout<<"PASS: real WinRT delayed results, action/error propagation, bounded timeout, cancellation and callback lifetime.\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
      catch(const hresult_error& e) { std::cerr<<to_string(e.message())<<'\n';return 1; }
}
