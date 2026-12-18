// Load the voltage setting into a DAC on the PET coincidence board.
// The DAC settings are all in millivolts
// The actual thresholds will not equal the threshold DAC settings due to built-in hysteresis, with the rising threshold being higher
// than the falling threshold. The true threshold can only be seen by probing test pads on the PCB.
// The high voltage values, in Volts, is equal the mV DAC settings times 0.40, so a DAC setting of 2500 will deliver the maximum high
// voltage of 1000 Volts.
//
// Author: Robert P. Johnson,  January 2026
// 

#include "PET.h"
#include "rp.h"
#include "rp_hw.h"
#include "rp_hw_calib.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <math.h>
#include <fcntl.h>

// DAC I2C addresses
#define U3DAC_ADDR  0b1100111
#define U4DAC_ADDR  0b1100110
#define U19DAC_ADDR 0b1100001
#define U20DAC_ADDR 0b1100000

int PET::dacLoad(int DAC, bool writeEEPROM, int volt) {
    // DAC:  1= Channel A threshold    2= Channel B threshold     3= Channel A HV    4 = Channel B HV
    // writeEEPROM:  set non-zero to write the provided DAC value into the non-volatile EEPROM memory
    // volt: DAC setting in millivolts
	// Note that the high voltage output will be the DAC output in mV times 0.4 (i.e. 400 volts output per volt input)

    if (DAC < 1 || DAC > 4) {
        snprintf(logmsg, sizeof(logmsg), "dacLoad: the requested DAC ID %d is out of range. Nothing will change.\n", DAC);
        logger(logmsg);		
		return EXIT_FAILURE;
	}
	
    string dacName[5];
	dacName[0] = "dummy";
	dacName[1] = "Ch A threshold";
    dacName[2] = "Ch B threshold";
    dacName[3] = "Ch A HV";	
	dacName[4] = "Ch B HV";

    auto HVcorr = [](float x, char chan) {
	    if (chan == 'A') return (x - 33.43)/0.7453;       
	    else return (x - 33.45)/0.7501;
    };

    float step = 0.806; // mV per DAC step
    uint16_t vsteps;
    if (volt > 0 && volt < 2500) {
        vsteps = roundf(volt / step);
    } else {
        snprintf(logmsg, sizeof(logmsg), "dacLoad: the requested voltage setting %d is out of range. The old setting remains.\n", volt);
        logger(logmsg);
        UARTmsg("ERROR: the requested DAC setting " + to_string(volt) + " is out of range.\n");
        return EXIT_FAILURE;
    }

    // --- Initialize I2C DAC ---
    int res, address = 0;
    uint8_t buf[5];

    int tpause = 0;
    switch (DAC) {
    case 1: res = rp_I2C_InitDevice("/dev/i2c-0", U3DAC_ADDR); tpause = 1;  break;
    case 2: res = rp_I2C_InitDevice("/dev/i2c-0", U4DAC_ADDR); tpause = 1; break;
    case 3: res = rp_I2C_InitDevice("/dev/i2c-0", U19DAC_ADDR); tpause = 3; break;
    case 4: res = rp_I2C_InitDevice("/dev/i2c-0", U20DAC_ADDR); tpause = 3; break;
        default: snprintf(logmsg, sizeof(logmsg), " dacLoad: bad DAC choice %d\n", DAC); logger(logmsg); return EXIT_FAILURE;
    }

    snprintf(logmsg, sizeof(logmsg), "dacLoad: I2C Init result: %d\n", res);
    logger(logmsg);
    char initresult[64];
    snprintf(initresult, sizeof(initresult), "|%d|", res);

    rp_I2C_getDevAddress(&address);
    snprintf(logmsg, sizeof(logmsg), "dacLoad: device address for DAC %d: %x\n", DAC, address);
    logger(logmsg);

    rp_I2C_setForceMode(true);

    // Prepare buffer for DAC write
    buf[0] = (writeEEPROM) ? 0b01100000 : 0b01000000;    // Write command, optionally including EEPROM write
    buf[1] = vsteps >> 4;                                // puts the upper 8 bits of vsteps into buf[1]
    buf[2] = (vsteps & 0x000F) << 4;                     // puts the lower 4 bits of vsteps in 4 higher-order bits of buf[2]

    // --- Write the voltage setting to the DAC ---
    res = rp_I2C_IOCTL_WriteBuffer(buf, 3);
	if (res != RP_OK) {
		snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR: DAC Write result: %d\n", res);
		logger(logmsg);
		return res;
	}
	snprintf(logmsg, sizeof(logmsg), "dacLoad string written to i2c: %02X %02X %02X\n", buf[0], buf[1], buf[2]);
	logger(logmsg);

    usleep(10000);   // a rather arbitrary delay before trying to read from the same DAC

    res = rp_I2C_IOCTL_ReadBuffer(buf, 5);
    if (res != RP_OK) {
        snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR 1: DAC Read result: %d\n", res);
		logger(logmsg);
	}
    snprintf(logmsg, sizeof(logmsg), "dacLoad, string read from i2c: %02X %02X %02X %02X %02X\n", buf[0], buf[1], buf[2], buf[3], buf[4]);
	logger(logmsg);

    if (writeEEPROM) {
		bool eepromReady = (buf[0] & 0x80) != 0; // Check if EEPROM write is complete (1 = Ready, 0 = Busy)
		int nTry = 1;
		while (!eepromReady) {
			usleep(10000); 
			res = rp_I2C_IOCTL_ReadBuffer(buf, 5);
			if (res != RP_OK) {
				snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR 2: DAC Read result: %d\n", res);
				logger(logmsg);
			}			
			eepromReady = (buf[0] & 0x80) != 0;
			nTry++;
			if (nTry >= 100) {
				snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR: unable to load EEPROM, buf[0]=%d", buf[0]);
				logger(logmsg);
				writeEEPROM = false;
				break;
			}
		}
	}

	// Reconstruct the active 12-bit DAC register value and check it against what was sent to the DAC
	uint16_t dacValue = ((uint16_t)buf[1] << 4) | (buf[2] >> 4);
	if (dacValue != vsteps) {
		snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR: DAC register read %d != register write %d\n", dacValue, vsteps);
		logger(logmsg);
	}

	// Reconstruct the stored 12-bit EEPROM value
	uint16_t eepromValue = (((uint16_t)buf[3] & 0x0F) << 8) | buf[4];
	
    if (writeEEPROM) {
		if (eepromValue != vsteps) {
			snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR: EEPROM register read %d != register write %d\n", eepromValue, vsteps);
			logger(logmsg);
		}
        snprintf(logmsg, sizeof(logmsg), "dacLoad: the DAC was written to the voltage %.1f mV; DAC=%d.\n", dacValue*step, dacValue);
        logger(logmsg);
        snprintf(logmsg, sizeof(logmsg), "dacLoad: the EEPROM was written to the voltage %.1f mV.\n", eepromValue*step);
        logger(logmsg);
    } else {
        snprintf(logmsg, sizeof(logmsg), "dacLoad: the DAC was written to the voltage %.1f mV; DAC=%d. No change to EEPROM.\n", dacValue*step, dacValue);
        logger(logmsg);
    }
    if (DAC < 3) {
        UARTmsg("STATUS: DAC " + dacName[DAC] + " was set to " + to_string(dacValue * step) + " mV\n");
    }
    else {
        UARTmsg("STATUS: DAC " + dacName[DAC] + " was set to program a high voltage of " + to_string(dacValue * step * 0.4) + " V\n");
    }
    
    // Read analog input pin (AIN)
    snprintf(logmsg, sizeof(logmsg), "dacLoad: pause %d seconds for the voltage to stabilize, and then measure it. . .\n",tpause);
    logger(logmsg);
    sleep(tpause);
    float vain3;
    uint32_t raw3;
    switch (DAC) {
        case 1: res = rp_ApinGetValue(RP_AIN0, &vain3, &raw3); break;
        case 2: res = rp_ApinGetValue(RP_AIN1, &vain3, &raw3); break;
        case 3: res = rp_ApinGetValue(RP_AIN2, &vain3, &raw3); break;
        case 4: res = rp_ApinGetValue(RP_AIN3, &vain3, &raw3); break;
    }
	if (res != RP_OK) {
		snprintf(logmsg, sizeof(logmsg), "dacLoad ERROR: ADC Read result: %d\n", res);
		logger(logmsg);
	}
    snprintf(logmsg, sizeof(logmsg), "dacLoad: read Voltage: %.3f V;    Raw ADC value: %u\n", vain3, raw3);
    logger(logmsg);
    if (DAC < 3) {
        UARTmsg("STATUS: measured voltage for DAC " + dacName[DAC] + " is " + to_string(vain3) + " V\n");
        return EXIT_SUCCESS;
    }
    float r1=10000000.;          // first resistance in the voltage divider, in ohms
    float r2=10200.;             // second resistance in the voltage divider, in ohms
    float scale=((r1+r2)/r2);
    float r_out=(scale*vain3);
	float r_corr = r_out;
	if (DAC == 3) r_corr = HVcorr(r_out, 'A');
	else r_corr = HVcorr(r_out, 'B');

    snprintf(logmsg, sizeof(logmsg), "dacLoad: high Voltage output is %.4f volts (uncorrected read value is %.4f volts).\n",r_corr, r_out);
    logger(logmsg);
    UARTmsg("STATUS: measured HV for DAC " + dacName[DAC] + " is " + to_string(r_corr) + " V\n");

    return EXIT_SUCCESS;
}
