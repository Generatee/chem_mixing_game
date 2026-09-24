################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Drivers/Board/Src/board.c 

OBJS += \
./Drivers/Board/Src/board.o 

C_DEPS += \
./Drivers/Board/Src/board.d 


# Each subdirectory must supply rules for building sources it contributes
Drivers/Board/Src/%.o Drivers/Board/Src/%.su Drivers/Board/Src/%.cyclo: ../Drivers/Board/Src/%.c Drivers/Board/Src/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m4 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32F411xE -c -I../Core/Inc -I../Application/Inc -I../Drivers/Board/Inc -I../Drivers/STM32F4xx_HAL_Driver/Inc -I../Drivers/STM32F4xx_HAL_Driver/Inc/Legacy -I../Drivers/CMSIS/Device/ST/STM32F4xx/Include -I../Drivers/CMSIS/Include -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-Drivers-2f-Board-2f-Src

clean-Drivers-2f-Board-2f-Src:
	-$(RM) ./Drivers/Board/Src/board.cyclo ./Drivers/Board/Src/board.d ./Drivers/Board/Src/board.o ./Drivers/Board/Src/board.su

.PHONY: clean-Drivers-2f-Board-2f-Src

