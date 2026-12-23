/*
    TruePeakDetector.h
 
    estimates the "true peak (inter-sample peak)" of a signal by 4x oversampling with a polyphase FIR interpolator,
    -> then taking the largest absolute value among the interpolated points.
 
    //Polyphase - 하나의 긴 FIR 필터를 여러개의 작은 필터(Phase)로 나누어 계산하는 방식
 
    => FIR Filter의 계수가
        : BS.1770-3의 Annex 2 여기에 제시되어있음
         (48차(order 48), 4-phase FIR 보간 필터의 계수표 - 4배 오버샘플링을 위한 네개의 계수 그룹을 의미)
        // 여기서 48차 (order 48)은 일반적으로 49개의 탭을 가진 FIR 을 의미함
     
     https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-5-202311-I!!PDF-E.pdf
        // 18p.
 
    **현재 이 코드에서는 계수를 직접 생성하지만, 실제 ITU 예시에서는 문서에 제시된 계수를 사용. 그리고 이 코드에서는 97 taps 를 사용하지만,
        -> ITU 예시에서는 48차, 4-phase 구현을 사용
            (이미 계산된 계수값을 표로 제공하는데, 그걸 사용함)
     
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>

class TruePeakDetector
{
public:
    static constexpr int oversampling = 4;
    
    //일반적인 if 문은 프로그램이 실행될때 조건을 검사하지만
    //ifndef는 컴파일이 시작되기 전처리단계에서 검사함
/*
 다른 헤더나, 컴파일 설정 or 내부 어디에서도 아래와 같은 매크로를 정의하지 않았다면
 
    #define TP_HALF_LENGTH 20
 
 아래는 FIR 필터의 설계파라미터
    - FIR 필터의 전체 탭수가
 */
#ifndef TP_HALF_LENGTH  //if not defined (정의되어있지 않다면 아래 코드 사용)
    static constexpr int halfLengthSamples = 12;
    //지금 내가 쓰고있는 FIR filter 의 계수가 97.
    //왼쪽 탭 48 + 중앙 탭 1 + 오른쪽 탭 48 이게 합쳐져서 97 = 4*24 + 1 이 된것
    // 근데 48은 12개의 샘플에 오버샘플링 해서 나온 값
#else                   //정의되어있다면 아래코드 사용
    static constexpr int halfLengthSamples = TP_HALF_LENGTH;
#endif                  //조건부 전처리 구간을 끝냄
    
    /*
     어디에서도
     TP_HALF_LENGTH 라는 매크로를 정의하지 않았다면
     */
#ifndef TP_KAISER_BETA
    static constexpr double kaiserBeta = 8.0;
#else
    static constexpr double kaiserBeta = TP_KAISER_BETA;
#endif


static constexpr int numTaps = oversampling * 2 * halfLengthSamples + 1;
    //97 for 12
static constexpr int tapsPerPhase = 2 * halfLengthSamples + 1 ;
    //phase 0 uses a 11, others one less
static constexpr int groupDelaySamples = halfLengthSamples;
    //(numTaps-1) / 2 / 4 (2로 나누고, 4로 나누면 지연 샘플이 나옴)
    //원래 지연시간이 D = (N - 1) / 2 였으니까 (대칭 FIR 필터의 그룹지연)
    //ex. D = (97-1) / (2*4) = 12 samples

 
    TruePeakDetector()
    //생성자. 일반적인 함수와는 달리 반환자료형 안씀
    //클래스 이름과 동일하게 함 <- 생성자의 이름은
    //이거 객체 하나 생성하면 coeffs, history, pos = 0 이라는 내부 데이터가 생긴다.
        //이 함수의 목적은 객체 내부의 데이터들을 초기화하는것 
    
{
        const auto h = makePrototype();
        //밑에서 정의되는 함수 -> h(Kaiser-windowed sinc 방식으로 FIR 필터의 계수 97개를 계산해서 반환) 를 반환한다.
        //makePrototype() 을 호출하면 계산된 97개의 계수 배열이 돌아오는 것
        
        // Phase-major layout: coeffs[p][k] = h[4k + p]
        for (int p = 0; p < oversampling; ++p)
            for (int k = 0; k < tapsPerPhase; ++k)
            {
                const int j = oversampling * k + p;
                //j =
                coeffs[(size_t) p][(size_t) k] = (j < numTaps) ? (float) h[(size_t) j] : 0.0f;
            }
        
        reset();
    }

    void reset()
    {
        history.fill (0.0f);
            //아래에서 선언한 histroy array -> 초기화 (position 도 초기화)
            //FIR 연산에서는 과거 입력도 참조하므로 <- 처음 필터를 실행할때는 과거 샘플이 존재하지 않으므로 과거 샘플이 없다는 것을 표현하기 위해 0으로 초기화
        pos = 0;
    }
    
// added for the true-peak ON/OFF switch
//push : store one sample WITHOUT running the FIR (one store). Used while true-peak limiting if OFF
    //so the history stays valid and switching it ON later has no start-up glitch
inline void push (float x) noexcept
    {
        pos = (pos + 1) & historyMask;
        history[(size_t) pos] = x;
    }
    
//samplePeakAtGroupDelay() : |x[n - groupDelay]|
//this is exactly what phase 0 of the polypahse
    //FIR returns (centre tap = 1, all other phase-0 taps are sinc zeros) without running the FIR
inline float samplePeakAtGroupDelay() const noexcept
    {
        return std::abs (history[(size_t) ((pos - groupDelaySamples) & historyMask)]);
    }
    // & history : - 값이 나올때 원형 버퍼의 범위에서 벗어나지 않게 해줌
    // 비트연산자 AND => 모듈로 연산처럼 작동함 
    
    

// Feed one sample : returns the largest |value| among the 4 interpolated points that belong to step
// they sit at waveform times (n - 12) + p/4, p = 0..3)
inline float process (float x) noexcept
    //x값이 입력되면 (하나의 샘플 값)
    //inline : 헤더 파일에 함수 정의를 작성할때 유용
{
    pos = (pos + 1) & historyMask;
        // &: AND 연산자 (비트 AND 연산자)
        // 32칸(아래에서 historyMask = 32라고 써놓음) Ring buffer 의 순환구조
            // c++ &(AND) 연산 : bit AND 연산이라서, 십진수 숫자를 이진수로 변환하고, 각 2진수를 AND 연산하면 그 buffer 크기 초과하는 값들은 모듈로 연산처럼 ring buffer 처리될 수 있게 됨
    
    history[(size_t) pos] = x;
    //history : 과거의 입력샘플들을 저장해두는 공간
    //FIR 이 과거 샘플 25개를 기억해두는 메모리
        //Truepeak off 상태에서도 push() 로 계속 채워서 on 으로 돌아와도 오류없게 함
    
    float peak = 0.0f;
        //피크 저장 변수
        //가 phase 의 계산 결과중 가장 큰 절대값을 peak 에 저장할것임 (지금은 초기화)
    
    for (int p = 0; p < oversampling; ++p)
    {
        float acc = 0.0f;
            //초기화 (acc = acuumulator)
            //accumulator : FIR 필터는 여러개의 곱셈 결과를 더해서 하나의 출력값을 만듦 -> 그 합계를 임시로 저장하는 변수
        
        for (int k = 0; k < tapsPerPhase; ++k)
            acc += coeffs[(size_t) p][(size_t) k] * history[(size_t) ((pos-k) & historyMask)];
            //coeffs[p][k] : 현재 Phase 의 FIR 계수
            //history[(pos-k) & historyMask] : 현재 위치에서 과거로 k만큼 떨어진 입력샘플
        
        const float a = std::abs(acc);
        peak = (a > peak) ? a : peak;
            //새로 계산한 절댓값 a 가 기존 Peak 보다 크면 a를 저장한다.
            //아니면 기존 peak 값 유지
    }
    
    return peak;
    /*
     1. Ring Buffer의 위치를 이동하고
     2. 입력 샘플 x를 history에 저장하고
     3. 각 Oversampling Phase에 대해 FIR 연산을 수행하고
     4. 각 Phase의 출력 절댓값 중 최댓값을 찾고
     5. 그 최댓값을 반환해.
     */
    
}

private:
    static constexpr int historySize = 32;
    static constexpr int historyMask = historySize - 1;

    // Modified Bessel function of the first kind, order 0 (power series).
    static double besselI0 (double x)
    // bessel function : kaiser window 의 모양을 계산하는데 사용됨 (FIR 필터를 만드는데 사용됨)
    // mac 급수 형태로 전개한것 (x=0 을 전개중심으로 하는것)
    {
        double sum = 1.0, term = 1.0;   //첫번째 항 1
        const double q = x * x * 0.25;

        for (int k = 1; k < 60; ++k)
        {
            term *= q / ((double) k * (double) k);  // q / k^2
            sum += term;
            if (term < 1.0e-14 * sum)
                break;
        }

        return sum;
    }

    static std::array<double, numTaps> makePrototype()
    // True peak 검출에 사용할 97개의 FIR filter 계수를 만들어서 반환하는 것
    {
        std::array<double, numTaps> h {};   //h라는 배열 생성 ({} : 모든 원소 0으로 초기화
        const double pi = std::acos(-1.0);
        //acos : 아크코사인 (입력과 출력의 관계를 뒤집음)
        //acos(-1.0) 은 cos 연산을 해서 -1.0 이 나오는 값이니까 cos(pi) = -1.0 따라서 pi 가 이렇게 정의되는 것
        //c++ 의 acos() 는 결과를 라디안 단위로 반환함
        const int center = (numTaps - 1) / 2; //가운데 탭
        const double i0Beta = besselI0 (kaiserBeta);
        
        for (int j = 0; j < numTaps; ++j)
        {
            //sinc with cutoff at the Original nyquist
            //97개의 계수 중 현재 계산하고 있는 위치가 중앙 탭으로 부터 얼마나 떨어져 있는지 계산
            const double t = (double) (j - center) / (double) oversampling;
            const double sinc = (t == 0.0) ? 1.0 : std::sin (pi * t) / (pi * t);
            
            //Kaiser window
            const double r = 2.0 * (double) j / (double) (numTaps - 1) - 1.0;
            const double window = besselI0 (kaiserBeta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0Beta;
            
            h[(size_t) j] = sinc * window;
        }
        
        return h;
    }
        
    //2차원 배열 : oversampling 이 4이므로 배열이 4개 있는 구조
    std::array<std::array<float, tapsPerPhase>, oversampling> coeffs {};
    std::array<float, historySize> history {};
    int pos = 0;
        

};
