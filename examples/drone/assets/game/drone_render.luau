-- The drone as it is seen: the airframe turned to where it flies (its body keeps one heading, which the chase
-- camera is reckoned from, so the body itself never turns) and the props spun while the engine runs.
local frame = machine.body("frame")
local airframe = machine.part("airframe")
local props = { machine.part("prop_fl"), machine.part("prop_fr"), machine.part("prop_bl"), machine.part("prop_br") }
local hand = { 1, -1, -1, 1 } -- each prop's way round, diagonal pairs alike

local heading, spin, rate = 0, 0, 0

function render(dt)
	if dt <= 0 then dt = 1 / 60 end
	-- The way it flies, against the body: +x its left, +z its forward. Turns are about up, left of forward positive.
	local v = frame:velocity()
	local ahead, left = vector.dot(v, frame:forward()), -vector.dot(v, frame:right())
	if ahead * ahead + left * left > tune.turn_from * tune.turn_from then
		local off = (math.deg(math.atan2(left, ahead)) - heading + 180) % 360 - 180
		local most = tune.turn_rate * dt
		heading = (heading + math.clamp(off * math.min(1, tune.turn_ease * dt), -most, most)) % 360
	end
	airframe:turn(heading)

	local want = machine.running() and tune.prop_rate or 0
	rate += (want - rate) * math.min(1, 2 * dt)
	spin = (spin + rate * dt) % 360
	for i, p in props do
		p:turn(spin * hand[i])
	end
end
