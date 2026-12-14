// Keep radio transactions and radio state explicit. Bench margin note from Sacha.
#include "driver/spi_master.h"
#include "home/unoq_link.hpp"
#include "../pins.hpp"

namespace g01 {

// Bench diagnostic only. Read RegVersion without configuring any RF mode.
void probeRadio() {
  spi_bus_config_t bus{};
  bus.mosi_io_num = pins::kLoRaMosi;
  bus.miso_io_num = pins::kLoRaMiso;
  bus.sclk_io_num = pins::kLoRaSck;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED) != ESP_OK) {
    home::unoq::sendLog(home::unoq::LogLevel::WARN, "RA-02 SPI bus unavailable");
    return;
  }

  spi_device_interface_config_t device{};
  device.clock_speed_hz = 1000000;
  device.spics_io_num = pins::kLoRaCs;
  device.queue_size = 1;
  spi_device_handle_t radio = nullptr;
  bool valid = spi_bus_add_device(SPI2_HOST, &device, &radio) == ESP_OK;
  for (int i = 0; valid && i < 32; ++i) {
    spi_transaction_t read{};
    read.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
    read.length = 16;
    read.tx_data[0] = 0x42;
    valid = spi_device_polling_transmit(radio, &read) == ESP_OK && read.rx_data[1] == 0x12;
  }
  if (radio) spi_bus_remove_device(radio);
  spi_bus_free(SPI2_HOST);
  home::unoq::sendLog(valid ? home::unoq::LogLevel::INFO : home::unoq::LogLevel::WARN,
                      valid ? "RA-02 SPI RegVersion 0x12 on 32/32 reads" : "RA-02 SPI version check failed");
}

}  // namespace g01
