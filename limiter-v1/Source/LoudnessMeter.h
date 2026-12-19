
/*
 LoudnessMeter.h
 
 ITU-R BS.1770.4 / EBU R128 loudness meter (header-only. no .cpp)
    // 이 헤더파일안에 클래스 선언 + 함수구현하겠다는 뜻
    //측정 알고리즘 자체는 ITU의 BS.1770, EBU R128은 그걸 방송에 적용한 권고
 
 Signal flow (per channel)
 
    **sub-block : 100ms 분량의 오디오 조각
 
    x ---> K-weighting filter (shelf -> high-pass) ---> y
      ---> y^2 accumulated over a 100 ms SUB-BLOCK (필터를 통과한 y 를 제곱해서 100ms 동안 누적)
      ---> per-channel mean square, weighted by G_c and summed over channels
          (각 채널마다 계산한 평균제곱 에너지에 가중치 G_c 를 곱한다음 합산
           일반적인 스테레오는 두 채널의 가중치가 각각 1 임)
      ---> energy of one sub-block: e[k]
          (여기서의 k 는 몇번째 100ms 구간인지 나타내는 인덱스)
 
    //그렇게 해서 만든 e[k]를 가지고 아래의 세가지 측정값을 만듦
    (M은 그 100ms 의 블럭 네개를 가지고 평균, S는 30개의 블럭을 가지고 평균)
 
    K-weighting -> 100ms energy e[k]
 
 Everything else is built from the sub-block energies e[k]:
 
    M : mean of the last 4 sub-blocks (400ms), no gating
    S : mean of the last 30 sub-blocks (3s), no gating
    I : every 100ms one 400ms ms gating block (mean of the last 4 sub-blocks,
        i.e. 75% overlap) is classified and stored in a histogram;
        the histogram is then gated twice (absolute -70LUFS, relative -10LU) to give the grogramme loudness
        // 0.4s 블록을 히스토그램에 쌓고 2단 게이팅
        //400ms 측정 창을 100ms 마다 갱신 -> 이전 측정 (4개의 subblock)과 겹치는 비율이 75%이다.
 
        //absolute Gate : -70LUFS 보다 조용한 블록 제외
        //Relative Gate : 전체음량을 기준으로 상대적으로 너무 조용한 블록 제외. 기준은 -10LU
 
    loudness = -0.691 + 10 * log10(energy)           [LUFS]
 
        //전력은 진폭의 제곱에 비례
        //energy E 가 평균 제곱에 기반한 에너지값이기 떄문에, 10 * log10을 사용
        //LUFS 는 K-weighting 을 거친 신호읲 평균 제곱 에너지를 기반으로 하므로 10log10 사용
 
    (-0.691 : BS.1770에서 사용하는 보정 상수. K-weighting filter 가 1kHz에서 올려주는 양을 상쇄.)
    (평균은 반드시 선형 영역에서 내야하기때문에, 마지막에 로그처리.
    이미 제곱된 양이기때문에 10log__ 계산식 사용. 20log__는 진폭(제곱전)값에 쓰는것)
 
    Real-time rules : prepare(), process() never does. The three results are published through std::atomic<float>, so the GUI thread can poll them without locks.
 
    //필요한 메모리를 미리 할당함. 여기서는 메모리를 새로 할당하지 않는 다는 뜻
    //실시간 오디오처리에서는 processBlcok() 에서 동적으로 메모리를 할당하면 처리 지연이나 오디오 끊김이 발생할수도 있음. process()는 절대 할당하지 않음 <- 48kHz 이고, 버퍼가 512 samples 라면 10.7ms 안에 무조건 끝내야 하고, 못 맞추면 소리가 끊김
        //그래서 할당은 재생전에 호스트가 부르는 prepare() 에서 한번만 하고, process()는 미리 만든 배열에 인덱스로만 접근
        //process() 의 할당은 힙 메모리를 동적으로 할당하는건데, 시간을 예측할 수 없으므로 피함
    //std::atomic<float> 은 GUI 와 오디오처리 스레드가 측정값을 안전하게 주고받기 위해 사용
 
 
    ** Integrated 는 시작부터 지금까지 모든 400ms 블록이 필요함
    근데, 그걸 배열에 계속 쌓으면 메모리가 한없이 늘고, audio 스레드에서 할당이 생김.
    또, 상대게이트는 먼저 평균을 구해 문턱을 정하고, 그 문턱 위만 다시 평균하는 두번의 패스가 필요하다.
 */

#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>


//=================================================================
//One biquad section, transposed direct form 2, double precision(float 대신 double 을 사용)
//the 38Hz high-pass has poles very close to z = 1, so float would lose accuracy
    //double 이 더 많은 유효자릿수를 제공하므로, 극점이 단위원에 가까운 필터를 계산할때 수치적인 안정성을 제공

struct LoudnessBiquad
    //struct : 사용자 정의 자료형 (LoudnessBiquad 라는 자료형을 직접 만드는 것)
    //LoudnessBiquad filter; <= 이렇게 객체를 생성할 수 있음
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        //b:입력신호 적용 계수, a:출력신호의 피드백에 적용되는 계수
    double z1 = 0.0, z2 = 0.0;
        //z:이전 계산의 일부를 저장해두는 중간 기억값 (입력, 출력 샘플 자체는 아님. 계산중간에 나온 값)
        //이전 샘플의 영향이 현재 계산에 얼마나 반영되어야 하는지를 담는 내부 상태 값
    
    inline double process (double x) noexcept
    //오디오 샘플 하나(x)를 입력받아 필터링 된 샘플 하나(y)를 반환하는 함수
    //y[n] = b0*x[n] + z1*[n]
    //[n] = 현재 시점(sample index)
    {
        const double y = b0 * x + z1; //현재 출력 계산
        
        z1 = b1 * x - a1 * y + z2;  //다음 샘플을 위한 첫번째 상태 계산
        //z1[n+1] = b1*x[n] - a1*y[n] + z2[n] <-현재시점에 가지고 있는 z2 상태값
        
        z2 = b2 * x - a2 * y;   //다음 샘플을 위한 두번째 상태 계산
        //z2[n+2] = b2*x[n] - a2y[n]
        
        //z1, z2 는 현재 샘플의 계산에 사용한 뒤 새로운 값으로 갱신됨
        return y;
    }
    
    //외부에서 double output = filter.process(input); <= 이렇게 사용할 수 있음
    
    void clear() noexcept { z1 = z2 = 0.0; }
    //필터 내부상태(이전 샘플 처리하면서 기억했던 값) 다시 초기화
};


//========================================================================
class LoudnessMeter
{
public:
    //Value shown for "no signal" (also the floor of every reading)
    static constexpr float silenceLufs = -120.0f;
    
    
    //Message thread / before playback.
    //Allocates and computes filter coefficients.
    void prepare (double sampleRate, int newNumChannels)
    {
        fs = sampleRate;
        numChannels = juce::jmax(1, newNumChannels);
        subBlockLength = juce::jmax(1, (int)std::lround(0.1 * fs)); //100ms
        
        channelWeights.assign ((size_t) numChannels, 1.0);
        channels.assign ((size_t) numChannels, channelState());
        subBlockSumSquares.assign ((size_t) numChannels, 0.0);
        
        
    }
}
