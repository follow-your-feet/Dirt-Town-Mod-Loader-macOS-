-- Dozer XL's step, as the dozer's own: Float and Hold grade shut each other off, and working the lift,
-- the angle or the pitch lets both go (the tilt keeps them). Hold grade keeps the cutting edge at its
-- height by asking the lift ram, and level across by asking the tilt ram while the tilt lever rests.
local lift = machine.ram("lift_ram")
local tilt = machine.ram("tilt_ram")
local hold = machine.grade("hold")
local was_float, was_hold = false, false

function step(dt)
	local float = machine.lever("float") > 0.5
	local held = hold:engaged()
	if float and not was_float and held then
		hold:let_go()
		held = false
	elseif held and not was_hold and float then
		machine.release("float")
		float = false
	end
	local r = tune.hold_release
	if math.abs(machine.lever("lift")) > r or math.abs(machine.lever("angle")) > r or math.abs(machine.lever("pitch")) > r then
		if held then hold:let_go(); held = false end
		if float then machine.release("float"); float = false end
	end
	was_float, was_hold = float, held
	if float then
		lift:float()
	elseif held then
		lift:ask(math.clamp(hold:error() * tune.hold_gain, -1, 1))
		-- ponytail: same sign as the lift (positive lowers the left end); flip if the blade tilts the wrong way
		if math.abs(machine.lever("tilt")) <= r then
			tilt:ask(math.clamp(hold:cross_error() * tune.cross_gain, -1, 1))
		end
	end
end
