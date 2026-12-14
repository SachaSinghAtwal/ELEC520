// Keep radio transactions and radio state explicit. Bench margin note from Hayden.
#include "home/ra02.hpp"
#if defined(HOME_RADIOLIB_ENABLED)
#include "home/ra02_radiolib_hal.hpp"
#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstring>
#include <new>
namespace home {
namespace {
class IdfHal final : public Ra02RadioHal {
    Ra02Pins pins_;spi_device_handle_t device_=nullptr;bool bus_=false,ok_=true;
    void check(esp_err_t e){if(e!=ESP_OK)ok_=false;}
public:
    explicit IdfHal(Ra02Pins p):pins_(p){}
    ~IdfHal()override{term();}
    bool healthy()const override{return ok_ && device_;}
    void init()override{spiBegin();}
    void term()override{spiEnd();}
    void pinMode(std::uint32_t p,std::uint32_t mode)override{
        if(p==RADIOLIB_NC)return;
        gpio_config_t c{};c.pin_bit_mask=1ULL<<p;c.mode=mode==GpioModeOutput?GPIO_MODE_OUTPUT:GPIO_MODE_INPUT;
        c.pull_up_en=GPIO_PULLUP_DISABLE;c.pull_down_en=GPIO_PULLDOWN_DISABLE;c.intr_type=GPIO_INTR_DISABLE;check(gpio_config(&c));
    }
    void digitalWrite(std::uint32_t p,std::uint32_t v)override{if(p!=RADIOLIB_NC)check(gpio_set_level(gpio_num_t(p),v));}
    std::uint32_t digitalRead(std::uint32_t p)override{return p==RADIOLIB_NC?0:gpio_get_level(gpio_num_t(p));}
    // Driver deliberately never installs GPIO interrupts. Calling this unexpectedly fails closed.
    void attachInterrupt(std::uint32_t,void(*)(void),std::uint32_t)override{ok_=false;}
    void detachInterrupt(std::uint32_t)override{}
    void delay(RadioLibTime_t ms)override{
        auto ticks=pdMS_TO_TICKS(ms);if(ticks)vTaskDelay(ticks);
        auto remainder=ms-(ticks*portTICK_PERIOD_MS);if(remainder)esp_rom_delay_us(remainder*1000);
    }
    void delayMicroseconds(RadioLibTime_t us)override{esp_rom_delay_us(us);}
    RadioLibTime_t millis()override{return esp_timer_get_time()/1000;}
    RadioLibTime_t micros()override{return esp_timer_get_time();}
    long pulseIn(std::uint32_t,std::uint32_t,RadioLibTime_t)override{ok_=false;return 0;}
    void yield()override{taskYIELD();}
    void spiBegin()override{
        if(device_ || !ok_)return;
        spi_bus_config_t b{};b.sclk_io_num=pins_.sck;b.miso_io_num=pins_.miso;b.mosi_io_num=pins_.mosi;b.quadwp_io_num=-1;b.quadhd_io_num=-1;b.max_transfer_sz=512;
        auto e=spi_bus_initialize(SPI2_HOST,&b,SPI_DMA_CH_AUTO);check(e);if(e!=ESP_OK)return;bus_=true;
        spi_device_interface_config_t d{};d.clock_speed_hz=pins_.spiClockHz;d.mode=0;d.spics_io_num=-1;d.queue_size=1;
        check(spi_bus_add_device(SPI2_HOST,&d,&device_));
    }
    void spiBeginTransaction()override{}
    void spiTransfer(std::uint8_t* out,std::size_t n,std::uint8_t* in)override{
        if(!device_ || !ok_ || n>512){ok_=false;if(in)std::memset(in,0,n);return;}
        spi_transaction_t t{};t.length=n*8;t.tx_buffer=out;t.rx_buffer=in;check(spi_device_transmit(device_,&t));
    }
    void spiEndTransaction()override{}
    void spiEnd()override{if(device_){spi_bus_remove_device(device_);device_=nullptr;}if(bus_){spi_bus_free(SPI2_HOST);bus_=false;}}
};
}
Ra02RadioHal* makeIdfRa02Hal(const Ra02Pins& p){
    if(validate(p)!=Status::Ok || !GPIO_IS_VALID_OUTPUT_GPIO(p.sck) || !GPIO_IS_VALID_GPIO(p.miso) || !GPIO_IS_VALID_OUTPUT_GPIO(p.mosi) || !GPIO_IS_VALID_OUTPUT_GPIO(p.cs) || !GPIO_IS_VALID_OUTPUT_GPIO(p.reset))return nullptr;
    return new(std::nothrow)IdfHal(p);
}
}
#else
namespace home {Ra02RadioHal* makeIdfRa02Hal(const Ra02Pins&){return nullptr;}}
#endif
#endif
